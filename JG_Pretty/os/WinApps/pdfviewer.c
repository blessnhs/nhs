#include "img_decode.h"

typedef unsigned char      BYTE;
typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long QWORD;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef unsigned long long size_t;

typedef void* HANDLE;
typedef void* HWND;
typedef void* HDC;
typedef void* HINSTANCE;
typedef void* HICON;
typedef void* HCURSOR;
typedef void* HBRUSH;
typedef void* HMENU;
typedef void* HGDIOBJ;
typedef void* HBITMAP;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)(((BYTE)(r)) | (((DWORD)(BYTE)(g)) << 8) | (((DWORD)(BYTE)(b)) << 16)))

#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_SIZE        0x0005
#define WM_PAINT       0x000F
#define WM_KEYDOWN     0x0100
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP   0x0202
#define WM_MOUSEMOVE   0x0200
#define WM_MOUSEWHEEL  0x020A

#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_VISIBLE          0x10000000U
#define CW_USEDEFAULT       ((int)0x80000000)
#define SRCCOPY             0x00CC0020U
#define TRANSPARENT         1
#define GENERIC_READ        0x80000000U
#define OPEN_EXISTING       3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10U

#define VK_LEFT  0x25
#define VK_UP    0x26
#define VK_RIGHT 0x27
#define VK_DOWN  0x28

typedef struct { int left, top, right, bottom; } RECT;
typedef struct { int x, y; } POINT;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra; int cbWndExtra;
    HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground;
    const char* lpszMenuName; const char* lpszClassName;
} WNDCLASSA;
typedef struct {
    HDC hdc; int fErase; RECT rcPaint; int fRestore; int fIncUpdate; BYTE rgbReserved[32];
} PAINTSTRUCT;
typedef struct {
    DWORD biSize; int biWidth; int biHeight; WORD biPlanes; WORD biBitCount;
    DWORD biCompression; DWORD biSizeImage; int biXPelsPerMeter; int biYPelsPerMeter;
    DWORD biClrUsed; DWORD biClrImportant;
} BITMAPINFOHEADER;
typedef struct {
    BITMAPINFOHEADER bmiHeader;
    DWORD bmiColors[1];
} BITMAPINFO;
typedef struct {
    DWORD dwFileAttributes;
    DWORD ftCreationTime[2];
    DWORD ftLastAccessTime[2];
    DWORD ftLastWriteTime[2];
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    DWORD dwReserved0;
    DWORD dwReserved1;
    char  cFileName[260];
    char  cAlternateFileName[14];
} WIN32_FIND_DATAA;
typedef struct {
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter;
    DWORD nFilterIndex; char* lpstrFile; DWORD nMaxFile;
    char* lpstrFileTitle; DWORD nMaxFileTitle; const char* lpstrInitialDir;
    const char* lpstrTitle; DWORD Flags; WORD nFileOffset; WORD nFileExtension;
    const char* lpstrDefExt; LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

DLLIMP WORD    RegisterClassA(const WNDCLASSA* wc);
DLLIMP HWND    CreateWindowExA(DWORD ex, const char* cls, const char* name, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, void* param);
DLLIMP int     ShowWindow(HWND hwnd, int cmd);
DLLIMP int     UpdateWindow(HWND hwnd);
DLLIMP int     InvalidateRect(HWND hwnd, const RECT* rc, int erase);
DLLIMP int     GetMessageA(MSG* msg, HWND hwnd, UINT fMin, UINT fMax);
DLLIMP int     TranslateMessage(const MSG* msg);
DLLIMP LRESULT DispatchMessageA(const MSG* msg);
DLLIMP LRESULT DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
DLLIMP HDC     BeginPaint(HWND hwnd, PAINTSTRUCT* ps);
DLLIMP int     EndPaint(HWND hwnd, const PAINTSTRUCT* ps);
DLLIMP HDC     GetDC(HWND hwnd);
DLLIMP int     ReleaseDC(HWND hwnd, HDC hdc);
DLLIMP int     GetClientRect(HWND hwnd, RECT* rc);
DLLIMP int     FillRect(HDC hdc, const RECT* rc, HBRUSH hbr);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     SetWindowTextA(HWND hwnd, const char* text);
DLLIMP HDC     CreateCompatibleDC(HDC hdc);
DLLIMP HBITMAP CreateCompatibleBitmap(HDC hdc, int cx, int cy);
DLLIMP HGDIOBJ SelectObject(HDC hdc, HGDIOBJ obj);
DLLIMP int     DeleteObject(HGDIOBJ obj);
DLLIMP int     BitBlt(HDC dst, int x, int y, int cx, int cy, HDC src, int x1, int y1, DWORD rop);
DLLIMP int     StretchDIBits(HDC hdc, int xD, int yD, int dW, int dH, int xS, int yS, int sW, int sH,
                             const void* bits, const BITMAPINFO* bmi, UINT usage, DWORD rop);


DLLIMP HBRUSH CreateSolidBrush(DWORD color);
DLLIMP int DeleteDC(HDC dc);
DLLIMP int SetBkMode(HDC dc, int mode);
DLLIMP DWORD SetTextColor(HDC dc, DWORD color);
DLLIMP int TextOutA(HDC dc, int x, int y, const char* str, int count);
DLLIMP int MoveToEx(HDC dc, int x, int y, POINT* old);
DLLIMP int LineTo(HDC dc, int x, int y);
DLLIMP HGDIOBJ CreatePen(int style, int width, DWORD color);
DLLIMP int StretchBlt(HDC dc, int x, int y, int w, int h, HDC src, int sx, int sy, int sw, int sh, DWORD rop);
DLLIMP int GetOpenFileNameA(OPENFILENAMEA* args);
DLLIMP HANDLE CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
DLLIMP int ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
DLLIMP int CloseHandle(HANDLE);
DLLIMP DWORD GetFileSize(HANDLE, DWORD*);
DLLIMP const char* GetCommandLineA(void);
#include "run_print.h"
DLLIMP int wsprintfA(char*, const char*, ...);
DLLIMP void ExitProcess(UINT);
DLLIMP void* malloc(size_t);
DLLIMP void free(void*);
DLLIMP void* calloc(size_t,size_t);
DLLIMP void* memcpy(void*,const void*,size_t);
DLLIMP void* memset(void*,int,size_t);

#define FILE_LIMIT (32U*1024*1024)
#define STREAM_LIMIT (16U*1024*1024)
#define OBJECT_LIMIT 16384
#define PAGE_LIMIT 512
#define PATH_CAP 256
#define TOOLBAR_H 42
#define FOOTER_H 28
#define WS_CHILD 0x40000000U
#define WM_COMMAND 0x0111
#define BACKGROUND RGB_W32(22,31,45)
#define BAR_COLOR RGB_W32(33,47,66)

typedef struct { const BYTE *p, *end; } Span;
typedef struct { Span body, stream; BYTE* owned; unsigned generation; } Object;
typedef struct { Object* objects; BYTE* file; unsigned* pages; unsigned count; } Document;

static int space(int ch) { return ch == 0 || ch == 9 || ch == 10 || ch == 12 || ch == 13 || ch == 32; }
static int delim(int ch) { return space(ch) || ch=='(' || ch==')' || ch=='<' || ch=='>' || ch=='[' || ch==']' || ch=='/' || ch=='%'; }
static int str_len(const char* s) { int n=0; while(s[n]) ++n; return n; }
static int min_int(int a,int b) { return a<b?a:b; }
static int max_int(int a,int b) { return a>b?a:b; }
static int equals(Span t,const char* s)
{
    if (!t.p) return 0;
    for (; t.p<t.end && *s; ++t.p,++s) if (*t.p!=(BYTE)*s) return 0;
    return t.p==t.end && !*s;
}

static Span token(Span* r)
{
    while (r->p<r->end)
    {
        if (space(*r->p)) ++r->p;
        else if (*r->p=='%') while (r->p<r->end && *r->p!=10 && *r->p!=13) ++r->p;
        else break;
    }
    const BYTE* start=r->p;
    if (start==r->end) return (Span){0,0};
    int ch=*r->p++;
    if (ch=='(')
    {
        int depth=1;
        while (r->p<r->end && depth)
        {
            ch=*r->p++;
            if (ch=='(') ++depth;
            else if (ch==')') --depth;
            else if (ch=='\\' && r->p<r->end) ++r->p;
        }
    }
    else if (ch=='<' && r->p<r->end && *r->p!='<')
    {
        while (r->p<r->end && *r->p!='>') ++r->p;
        if (r->p<r->end) ++r->p;
    }
    else if ((ch=='<' || ch=='>') && r->p<r->end && *r->p==ch) ++r->p;
    else if (ch=='/' || !delim(ch)) while (r->p<r->end && !delim(*r->p)) ++r->p;
    return (Span){start,r->p};
}

static int uint_token(Span t,unsigned* out)
{
    unsigned value=0;
    if (!t.p || t.p==t.end) return 0;
    for (;t.p<t.end;++t.p)
    {
        if (*t.p<'0'||*t.p>'9'||value>100000000U) return 0;
        value=value*10+(*t.p-'0');
    }
    *out=value;
    return 1;
}

static int number(Span t,double* out)
{
    if (!t.p || t.p==t.end) return 0;
    int sign=1, digits=0;
    if (*t.p=='-'||*t.p=='+') { if (*t.p=='-') sign=-1; ++t.p; }
    double value=0;
    while(t.p<t.end && *t.p>='0' && *t.p<='9')
    {
        value=value*10+(*t.p++-'0');
        if (value>1000000.0) return 0;
        ++digits;
    }
    if (t.p<t.end && *t.p=='.')
    {
        ++t.p;
        double factor=0.1;
        while(t.p<t.end && *t.p>='0' && *t.p<='9') { value+=factor*(*t.p++-'0'); factor*=0.1; ++digits; }
    }
    if (!digits || t.p!=t.end) return 0;
    *out=sign*value;
    return 1;
}

static Span value(Span* input)
{
    Span first=token(input);
    if (!first.p) return first;
    if (equals(first,"<<") || equals(first,"["))
    {
        int depth=1;
        Span t;
        while ((t=token(input)).p)
        {
            if (equals(t,"<<") || equals(t,"[")) ++depth;
            else if ((equals(t,">>") || equals(t,"]")) && !--depth) break;
        }
        first.end=input->p;
    }
    else
    {
        unsigned n;
        Span look=*input;
        if (uint_token(first,&n) && uint_token(token(&look),&n) && equals(token(&look),"R"))
        {
            *input=look;
            first.end=input->p;
        }
    }
    return first;
}

static Span dict_get(Span dict,const char* key)
{
    if (!dict.p || !equals(token(&dict),"<<")) return (Span){0,0};
    Span n;
    while ((n=token(&dict)).p && n.p[0]=='/')
    {
        Span v=value(&dict);
        if (equals(n,key)) return v;
    }
    return (Span){0,0};
}

static unsigned reference(Span v)
{
    unsigned id, generation;
    if (!v.p || !uint_token(token(&v),&id) || !uint_token(token(&v),&generation) ||
        !equals(token(&v),"R") || id>=OBJECT_LIMIT) return 0;
    return id;
}

static Span resolve(const Document* d,Span v)
{
    unsigned id=reference(v);
    return id ? d->objects[id].body : v;
}

static int prefix(Span at,const char* word)
{
    for(;*word;++word,++at.p) if(at.p==at.end || *at.p!=(BYTE)*word) return 0;
    return 1;
}

static Span get_stream(Object* obj,BYTE** owned)
{
    *owned=0;
    if (!obj->stream.p) return (Span){0,0};
    Span filter=dict_get(obj->body,"/Filter");
    if (!filter.p || equals(filter,"null")) return obj->stream;
    Span sequence=filter;
    if (equals(token(&sequence),"["))
    {
        Span name=token(&sequence);
        if (!equals(token(&sequence),"]")) return (Span){0,0};
        filter=name;
    }
    if (!equals(filter,"/FlateDecode") && !equals(filter,"/Fl")) return (Span){0,0};
    img_u32 size;
    if (!img_zlib_decompress(obj->stream.p,(img_u32)(obj->stream.end-obj->stream.p),
                             owned,&size,STREAM_LIMIT)) return (Span){0,0};
    if (!*owned) return (Span){0,0};
    return (Span){*owned,*owned+size};
}

static int index_objects(Document* d,Span input)
{
    Span first;
    while ((first=token(&input)).p)
    {
        if (equals(first,"trailer"))
        {
            Span trailer=value(&input);
            if (dict_get(trailer,"/Encrypt").p) return 0;
            continue;
        }
        unsigned id,gen;
        Span look=input;
        if (!uint_token(first,&id) || !uint_token(token(&look),&gen) || !equals(token(&look),"obj")) continue;
        input=look;
        Span body=value(&input), raw={0,0};
        Span after=input;
        if (equals(token(&after),"stream"))
        {
            if(after.p<after.end && *after.p==13) ++after.p;
            if(after.p<after.end && *after.p==10) ++after.p;
            const BYTE* start=after.p;
            unsigned n;
            Span len=dict_get(body,"/Length");
            if (uint_token(len,&n) && (size_t)(after.end-after.p)>=n)
            {
                after.p+=n;
                raw=(Span){start,after.p};
                if (!equals(token(&after),"endstream")) return 0;
            }
            else
            {
                while (after.p<after.end && !prefix(after,"endstream")) ++after.p;
                if (after.p==after.end) return 0;
                raw=(Span){start,after.p};
                after.p+=9;
            }
            input=after;
        }
        if (!body.p || !equals(token(&input),"endobj")) return 0;
        if (id && id<OBJECT_LIMIT)
        {
            d->objects[id]=(Object){body,raw,0,gen};
            if (equals(dict_get(body,"/Type"),"/XRef") && dict_get(body,"/Encrypt").p) return 0;
        }
    }
    return 1;
}

static void expand_objects(Document* d)
{
    size_t decodedBytes=0;
    for (unsigned i=1;i<OBJECT_LIMIT;++i)
    {
        Object* obj=&d->objects[i];
        if (!equals(dict_get(obj->body,"/Type"),"/ObjStm")) continue;
        unsigned n,first;
        if (!uint_token(dict_get(obj->body,"/N"),&n) || n>OBJECT_LIMIT ||
            !uint_token(dict_get(obj->body,"/First"),&first)) continue;
        Span data=get_stream(obj,&obj->owned);
        if (obj->owned && data.p)
        {
            size_t bytes=(size_t)(data.end-data.p);
            if(bytes>FILE_LIMIT-decodedBytes)
            {
                free(obj->owned);
                obj->owned=0;
                continue;
            }
            decodedBytes+=bytes;
        }
        if (!data.p || first>(size_t)(data.end-data.p)) continue;
        Span index={data.p,data.p+first};
        for (unsigned j=0;j<n;++j)
        {
            unsigned id,offset;
            if (!uint_token(token(&index),&id) || !uint_token(token(&index),&offset)) break;
            if (id && id<OBJECT_LIMIT && !d->objects[id].body.p &&
                offset<(size_t)(data.end-index.end))
            {
                Span child={index.end+offset,data.end};
                d->objects[id].body=value(&child);
            }
        }
    }
}

static void collect_pages(Document* d,unsigned id,int depth,unsigned* budget)
{
    if (!id || depth>=32 || d->count>=PAGE_LIMIT || !*budget) return;
    --*budget;
    Span body=d->objects[id].body;
    Span type=dict_get(body,"/Type");
    if (equals(type,"/Page")) {d->pages[d->count++]=id;return;}
    if (!equals(type,"/Pages")) return;
    Span kids=resolve(d,dict_get(body,"/Kids"));
    if (!kids.p || !equals(token(&kids),"[")) return;
    Span child;
    while (*budget && d->count<PAGE_LIMIT && (child=value(&kids)).p && !equals(child,"]"))
        collect_pages(d,reference(child),depth+1,budget);
}

static void destroy_document(Document* d)
{
    if(d->objects)
    {
        for(unsigned i=1;i<OBJECT_LIMIT;++i) if(d->objects[i].owned) free(d->objects[i].owned);
        free(d->objects);
    }
    if(d->pages) free(d->pages);
    if(d->file) free(d->file);
    *d=(Document){0};
}

static int open_document(Document* d,const char* path)
{
    HANDLE file=CreateFileA(path,GENERIC_READ,1,0,OPEN_EXISTING,0x08000000U,0);
    if (file==INVALID_HANDLE_VALUE) return 0;
    DWORD high=0,got=0;
    DWORD bytes=GetFileSize(file,&high);
    if (!high && bytes>=8 && bytes<=FILE_LIMIT) d->file=malloc(bytes);
    int ok=d->file && ReadFile(file,d->file,bytes,&got,0) && got==bytes;
    CloseHandle(file);
    if (!ok || !prefix((Span){d->file,d->file+bytes},"%PDF-")) return 0;
    d->objects=calloc(OBJECT_LIMIT,sizeof(Object));
    d->pages=malloc(PAGE_LIMIT*sizeof(unsigned));
    if(!d->objects || !d->pages || !index_objects(d,(Span){d->file,d->file+bytes})) return 0;
    expand_objects(d);
    unsigned budget=OBJECT_LIMIT;
    for(unsigned i=1;i<OBJECT_LIMIT && !d->count && budget;++i)
        if (equals(dict_get(d->objects[i].body,"/Type"),"/Catalog"))
            collect_pages(d,reference(dict_get(d->objects[i].body,"/Pages")),0,&budget);
    return d->count>0;
}

typedef struct { double a,b,c,d,e,f; } Matrix;
typedef struct {
    Matrix ctm;
    DWORD fill, stroke;
    double lineWidth;
} Graphics;
typedef struct {
    HDC dc;
    Graphics g, saves[16];
    int depth, partial, images;
    double pageX,pageY,pageScale;
    double textX,textY,lineX,lineY,leading,fontSize;
    Matrix text;
    POINT path[256];
    int pathCount, closed, rectangle;
    Span resources;
    Document* document;
} Painter;

static Document document;
static unsigned currentPage;
static HBRUSH baseBrush,barBrush;
static HDC pageDC;
static HBITMAP pageBitmap;
static int pageWidth,pageHeight,pagePartial;
static int zoomFactor=100,panX,panY;
static const char* notice="Open a PDF document.";
int _fltused;

static Matrix identity(void) { return (Matrix){1,0,0,1,0,0}; }

static Matrix concat(Matrix x,Matrix y)
{
    return (Matrix){x.a*y.a+x.c*y.b,x.b*y.a+x.d*y.b,x.a*y.c+x.c*y.d,x.b*y.c+x.d*y.d,
                    x.a*y.e+x.c*y.f+x.e,x.b*y.e+x.d*y.f+x.f};
}

static int coordinate(double value)
{
    if (!(value>=-16384.0)) return -16384;
    if (value>16384.0) return 16384;
    return (int)value;
}

static POINT point(const Painter* p,double x,double y)
{
    Matrix m=p->g.ctm;
    double dx=m.a*x+m.c*y+m.e,dy=m.b*x+m.d*y+m.f;
    return (POINT){coordinate((dx-p->pageX)*p->pageScale),coordinate((p->pageY-dy)*p->pageScale)};
}

static BYTE channel(double v)
{
    return v<=0 ? 0 : v>=1 ? 255 : (BYTE)(v*255+0.5);
}

static void path_add(Painter* p,double x,double y)
{
    if(p->pathCount<256) p->path[p->pathCount++]=point(p,x,y);
    else p->partial=1;
}

static void paint_path(Painter* p,int fill,int stroke)
{
    if (fill && p->rectangle && p->pathCount==4)
    {
        POINT a=p->path[0], b=p->path[2];
        if ((p->path[1].x==a.x || p->path[1].y==a.y) &&
            (p->path[3].x==a.x || p->path[3].y==a.y))
        {
            RECT r={min_int(a.x,b.x),min_int(a.y,b.y),max_int(a.x,b.x),max_int(a.y,b.y)};
            HBRUSH brush=CreateSolidBrush(p->g.fill);
            if (brush) {FillRect(p->dc,&r,brush); DeleteObject(brush);}
        }
        else p->partial=1;
    }
    else if (fill && p->pathCount) p->partial=1;
    if (stroke && p->pathCount>1)
    {
        int width=max_int(1,min_int(32,coordinate(p->g.lineWidth*p->pageScale)));
        HGDIOBJ pen=CreatePen(0,width,p->g.stroke);
        if(pen)
        {
            HGDIOBJ previous=SelectObject(p->dc,pen);
            MoveToEx(p->dc,p->path[0].x,p->path[0].y,0);
            for(int i=1;i<p->pathCount;++i) LineTo(p->dc,p->path[i].x,p->path[i].y);
            if(p->closed) LineTo(p->dc,p->path[0].x,p->path[0].y);
            if(previous) SelectObject(p->dc,previous);
            DeleteObject(pen);
        }
    }
    p->pathCount=p->rectangle=p->closed=0;
}

static int hex(int c)
{
    if(c>='0' && c<='9') return c-'0';
    if(c>='A' && c<='F') return c-'A'+10;
    if(c>='a' && c<='f') return c-'a'+10;
    return -1;
}

static int text_byte(Span* str,int isHex)
{
    if(str->p>=str->end) return -1;
    int c=*str->p++;
    if(isHex)
    {
        while(space(c) && str->p<str->end) c=*str->p++;
        c=hex(c);
        if(c<0) return -1;
        while(str->p<str->end && space(*str->p)) ++str->p;
        int low=str->p<str->end ? hex(*str->p++) : 0;
        return low<0 ? -1 : c*16+low;
    }
    if(c!='\\' || str->p==str->end) return c;
    c=*str->p++;
    if(c>='0'&&c<='7')
    {
        int n=c-'0';
        for(int i=0;i<2 && str->p<str->end && *str->p>='0' && *str->p<='7';++i)
            n=n*8+(*str->p++-'0');
        return n&255;
    }
    if (c==13 || c==10)
    {
        if(c==13 && str->p<str->end && *str->p==10) ++str->p;
        return -2;
    }
    if(c=='n'||c=='r'||c=='t'||c=='f'||c=='b') return ' ';
    return c;
}

static void show_text(Painter* p,Span str)
{
    if(!str.p || str.end-str.p<2 || (*str.p!='(' && *str.p!='<')) {p->partial=1;return;}
    int isHex=*str.p=='<';
    ++str.p;
    --str.end;
    while(str.p<str.end)
    {
        char text[128];
        int n=0;
        for(;n<(int)sizeof(text) && str.p<str.end;)
        {
            int c=text_byte(&str,isHex);
            if(c==-2) continue;
            if(c<0) {p->partial=1;break;}
            if(c<32 || c>126) {p->partial=1;c='?';}
            text[n++]=(char)c;
        }
        if(!n) break;
        double x=p->text.a*p->textX+p->text.c*p->textY+p->text.e;
        double y=p->text.b*p->textX+p->text.d*p->textY+p->text.f;
        POINT pos=point(p,x,y);
        SetTextColor(p->dc,p->g.fill);
        TextOutA(p->dc,pos.x,pos.y-15,text,n);
        p->textX+=n*p->fontSize*0.53;
    }
}

static void next_line(Painter* p)
{
    p->lineY-=p->leading;
    p->textX=p->lineX;
    p->textY=p->lineY;
}

static void show_array(Painter* p,Span array)
{
    if(!array.p || !equals(token(&array),"[")) {p->partial=1;return;}
    Span item;
    while((item=token(&array)).p && !equals(item,"]"))
    {
        double adjustment;
        if(number(item,&adjustment)) p->textX-=adjustment*p->fontSize/1000;
        else show_text(p,item);
    }
}

static void draw_xobject(Painter* p,Span name)
{
    if(++p->images>32) {p->partial=1;return;}
    char key[128];
    if(!name.p || name.end-name.p>=sizeof(key)) {p->partial=1;return;}
    size_t n=(size_t)(name.end-name.p);
    memcpy(key,name.p,n);
    key[n]=0;
    Span xobjects=resolve(p->document,dict_get(p->resources,"/XObject"));
    unsigned id=reference(dict_get(xobjects,key));
    if (!id) {p->partial=1;return;}
    Object* img=&p->document->objects[id];
    Matrix m=p->g.ctm;
    Span filter=dict_get(img->body,"/Filter");
    if (!equals(dict_get(img->body,"/Subtype"),"/Image") ||
        (!equals(filter,"/DCTDecode") && !equals(filter,"/DCT")) ||
        !img->stream.p || m.b!=0 || m.c!=0 || m.a<=0 || m.d<=0)
    {
        p->partial=1;
        return;
    }
    int width,height;
    img_u8* bitmap=0;
    if(!img_decode_any(img->stream.p,(img_u32)(img->stream.end-img->stream.p),4096,
                       RGB_W32(255,255,255),&width,&height,&bitmap,0)) {p->partial=1;return;}
    POINT a=point(p,0,1),b=point(p,1,0);
    BITMAPINFO info={.bmiHeader={.biSize=sizeof(BITMAPINFOHEADER),.biWidth=width,.biHeight=-height,
                                .biPlanes=1,.biBitCount=32}};
    if(b.x>a.x && b.y>a.y)
        StretchDIBits(p->dc,a.x,a.y,b.x-a.x,b.y-a.y,0,0,width,height,bitmap,&info,0,SRCCOPY);
    free(bitmap);
}

static void use_font(Painter* p,Span name,double size)
{
    p->fontSize=size>0 ? size : 12;
    char key[64];
    if(!name.p || name.end-name.p>=sizeof(key)) {p->partial=1;return;}
    size_t n=(size_t)(name.end-name.p);
    memcpy(key,name.p,n);
    key[n]=0;
    Span fonts=resolve(p->document,dict_get(p->resources,"/Font"));
    Span font=resolve(p->document,dict_get(fonts,key));
    if(equals(dict_get(font,"/Subtype"),"/Type0") || equals(dict_get(font,"/Subtype"),"/Type3"))
        p->partial=1;
}

static void content_ops(Painter* p,Span stream)
{
    Span args[16],op;
    double nums[16];
    unsigned count=0, budget=2000000;
    while(budget-- && (op=value(&stream)).p)
    {
        double n;
        int isNumber=number(op,&n);
        int start=*op.p;
        if (isNumber || start=='/' || start=='(' || start=='[' || start=='<')
        {
            if(count<16) {args[count]=op;nums[count++]=isNumber?n:0;}
            else p->partial=1;
            continue;
        }
        double* a=nums;
        if(equals(op,"BT")) {p->text=identity();p->textX=p->textY=p->lineX=p->lineY=0;}
        else if(equals(op,"ET")) {}
        else if(equals(op,"Tf") && count==2) use_font(p,args[0],a[1]);
        else if(equals(op,"Tm") && count==6)
        {
            p->text=(Matrix){a[0],a[1],a[2],a[3],a[4],a[5]};
            p->textX=p->textY=p->lineX=p->lineY=0;
        }
        else if((equals(op,"Td") || equals(op,"TD")) && count==2)
        {
            if(equals(op,"TD")) p->leading=-a[1];
            p->lineX+=a[0];p->lineY+=a[1];
            p->textX=p->lineX;p->textY=p->lineY;
        }
        else if(equals(op,"TL") && count==1) p->leading=a[0];
        else if(equals(op,"T*")) next_line(p);
        else if(equals(op,"Tj") && count==1) show_text(p,args[0]);
        else if(equals(op,"TJ") && count==1) show_array(p,args[0]);
        else if(equals(op,"'") && count==1) {next_line(p);show_text(p,args[0]);}
        else if(equals(op,"q")) {if(p->depth<16) p->saves[p->depth++]=p->g;else p->partial=1;}
        else if(equals(op,"Q")) {if(p->depth) p->g=p->saves[--p->depth];else p->partial=1;}
        else if(equals(op,"cm") && count==6) p->g.ctm=concat(p->g.ctm,(Matrix){a[0],a[1],a[2],a[3],a[4],a[5]});
        else if(equals(op,"w") && count==1) p->g.lineWidth=a[0];
        else if((equals(op,"g") || equals(op,"G")) && count==1)
        {
            BYTE shade=channel(a[0]);
            if(start=='g') p->g.fill=RGB_W32(shade,shade,shade);
            else p->g.stroke=RGB_W32(shade,shade,shade);
        }
        else if((equals(op,"rg") || equals(op,"RG")) && count==3)
        {
            DWORD color=RGB_W32(channel(a[0]),channel(a[1]),channel(a[2]));
            if(start=='r') p->g.fill=color;else p->g.stroke=color;
        }
        else if(equals(op,"re") && count==4)
        {
            if(p->pathCount) p->partial=1;
            p->pathCount=0;
            p->closed=p->rectangle=1;
            path_add(p,a[0],a[1]);path_add(p,a[0]+a[2],a[1]);
            path_add(p,a[0]+a[2],a[1]+a[3]);path_add(p,a[0],a[1]+a[3]);
        }
        else if(equals(op,"m") && count==2)
        {
            if(p->pathCount) p->partial=1;
            p->pathCount=p->closed=p->rectangle=0;
            path_add(p,a[0],a[1]);
        }
        else if(equals(op,"l") && count==2) path_add(p,a[0],a[1]);
        else if(equals(op,"h")) p->closed=1;
        else if(equals(op,"S") || equals(op,"s")) {if(start=='s') p->closed=1;paint_path(p,0,1);}
        else if(equals(op,"f") || equals(op,"f*") || equals(op,"F")) paint_path(p,1,0);
        else if(equals(op,"B") || equals(op,"B*") || equals(op,"b") || equals(op,"b*"))
        {if(start=='b') p->closed=1;paint_path(p,1,1);}
        else if(equals(op,"n")) paint_path(p,0,0);
        else if(equals(op,"Do") && count==1) draw_xobject(p,args[0]);
        else if(equals(op,"BI")) {p->partial=1;break;}
        else if(!equals(op,"J") && !equals(op,"j") && !equals(op,"M")) p->partial=1;
        count=0;
    }
    if(stream.p<stream.end) p->partial=1;
}

static Span inherited(unsigned id,const char* key)
{
    for(int depth=0;id && depth<32;++depth)
    {
        Span body=document.objects[id].body;
        Span found=dict_get(body,key);
        if(found.p) return resolve(&document,found);
        id=reference(dict_get(body,"/Parent"));
    }
    return (Span){0,0};
}

static void read_box(unsigned id,double* box)
{
    Span span=inherited(id,"/CropBox");
    if(!span.p) span=inherited(id,"/MediaBox");
    double values[4];
    if(!span.p || !equals(token(&span),"[")) return;
    for(int i=0;i<4;++i) if(!number(token(&span),&values[i])) return;
    if(values[2]>values[0] && values[3]>values[1])
        for(int i=0;i<4;++i) box[i]=values[i];
}

static void render_object(Painter* painter,unsigned ref)
{
    BYTE* owned;
    Span stream=get_stream(&document.objects[ref],&owned);
    if(stream.p) content_ops(painter,stream);
    else painter->partial=1;
    if(owned) free(owned);
}

static void release_page(void)
{
    if(pageDC) DeleteDC(pageDC);
    if(pageBitmap) DeleteObject(pageBitmap);
    pageDC=0;pageBitmap=0;
}

static int render_page(HDC dc)
{
    unsigned id=document.pages[currentPage];
    double box[4]={0,0,612,792};
    read_box(id,box);
    double width=box[2]-box[0],height=box[3]-box[1];
    double maxDim=width>height?width:height;
    double scale=maxDim>1400?1400/maxDim:1;
    pageWidth=max_int(1,coordinate(width*scale));
    pageHeight=max_int(1,coordinate(height*scale));
    pageDC=CreateCompatibleDC(dc);
    pageBitmap=pageDC?CreateCompatibleBitmap(dc,pageWidth,pageHeight):0;
    if(!pageBitmap) {release_page();return 0;}
    SelectObject(pageDC,pageBitmap);
    RECT sheet={0,0,pageWidth,pageHeight};
    HBRUSH white=CreateSolidBrush(RGB_W32(255,255,255));
    if(white) {FillRect(pageDC,&sheet,white);DeleteObject(white);}
    SetBkMode(pageDC,TRANSPARENT);

    Painter p={0};
    p.dc=pageDC;
    p.g.ctm=p.text=identity();
    p.g.lineWidth=1;
    p.pageX=box[0];p.pageY=box[3];p.pageScale=scale;
    p.fontSize=12;p.leading=14;
    p.resources=inherited(id,"/Resources");
    p.document=&document;

    double rotation=0;
    if(number(inherited(id,"/Rotate"),&rotation) && rotation!=0) p.partial=1;
    Span contents=dict_get(document.objects[id].body,"/Contents");
    unsigned ref=reference(contents);
    if(ref && document.objects[ref].stream.p) render_object(&p,ref);
    else if(contents.p && !equals(contents,"null"))
    {
        contents=resolve(&document,contents);
        if(contents.p && equals(token(&contents),"["))
        {
            Span item;
            unsigned streams=0;
            while (streams++<128 && (item=value(&contents)).p && !equals(item,"]"))
            {
                ref=reference(item);
                if(ref) render_object(&p,ref); else p.partial=1;
            }
            if(streams>128) p.partial=1;
        }
        else p.partial=1;
    }
    pagePartial=p.partial;
    return 1;
}

static char openPath[PATH_CAP];

static void load_file(const char* path)
{
    int length=0;
    Document incoming={0};
    if(!open_document(&incoming,path))
    {
        destroy_document(&incoming);
        notice="Could not open PDF. Check the file format, encryption and 32 MiB limit.";
        return;
    }
    release_page();
    destroy_document(&document);
    document=incoming;
    currentPage=0;
    zoomFactor=100;
    panX=panY=0;
    notice=0;
    while(path[length] && length<PATH_CAP-1) { openPath[length]=path[length]; ++length; }
    openPath[length]=0;
}

static void open_dialog(HWND window)
{
    char path[PATH_CAP]={0};
    OPENFILENAMEA args={0};
    args.lStructSize=sizeof(args);
    args.hwndOwner=window;
    args.lpstrFile=path;
    args.nMaxFile=sizeof(path);
    args.lpstrFilter="PDF documents\0*.pdf\0\0";
    args.lpstrTitle="Open PDF document";
    if(GetOpenFileNameA(&args)) load_file(path);
}

static void move_page(int direction)
{
    if(!document.count) return;
    int target=(int)currentPage+direction;
    if(target<0 || (unsigned)target>=document.count) return;
    currentPage=(unsigned)target;
    panX=panY=0;
    notice=0;
    release_page();
}

static void zoom(int direction)
{
    if(!document.count) return;
    zoomFactor=max_int(25,min_int(400,zoomFactor+direction*25));
    panX=panY=0;
    notice=0;
}

static void draw_page(HDC dc,int width,int height)
{
    int fit=min_int(width*1000/pageWidth,height*1000/pageHeight);
    double scale=(double)fit*zoomFactor/100000;
    if(scale<=0) return;
    int w=max_int(1,coordinate(pageWidth*scale)),h=max_int(1,coordinate(pageHeight*scale));
    int displayW=min_int(w,width),displayH=min_int(h,height);
    int sw=min_int(pageWidth,max_int(1,coordinate(displayW/scale)));
    int sh=min_int(pageHeight,max_int(1,coordinate(displayH/scale)));
    int halfX=(pageWidth-sw)/2,halfY=(pageHeight-sh)/2;
    panX=max_int(-halfX,min_int(pageWidth-sw-halfX,panX));
    panY=max_int(-halfY,min_int(pageHeight-sh-halfY,panY));
    StretchBlt(dc,(width-displayW)/2,TOOLBAR_H+(height-displayH)/2,displayW,displayH,
               pageDC,halfX+panX,halfY+panY,sw,sh,SRCCOPY);
}

static void paint_window(HWND window)
{
    PAINTSTRUCT ps;
    HDC dc=BeginPaint(window,&ps);
    RECT client;
    if(dc && GetClientRect(window,&client))
    {
        int bottom=max_int(TOOLBAR_H,client.bottom-FOOTER_H);
        RECT top={0,0,client.right,TOOLBAR_H};
        RECT view={0,TOOLBAR_H,client.right,bottom};
        RECT footer={0,bottom,client.right,client.bottom};
        FillRect(dc,&top,barBrush);
        FillRect(dc,&view,baseBrush);
        FillRect(dc,&footer,barBrush);
        if(document.count && client.right>0 && bottom>TOOLBAR_H)
        {
            if(!pageBitmap && !render_page(dc)) notice="Could not allocate the PDF page.";
            if(pageBitmap) draw_page(dc,client.right,bottom-TOOLBAR_H);
        }
        char line[120];
        const char* label=notice;
        if(!label && document.count)
        {
            wsprintfA(line,"Page %u / %u  |  %d%% of fit%s",currentPage+1,document.count,zoomFactor,
                      pagePartial ? "  |  Some PDF content could not be rendered" : "");
            label=line;
        }
        if(label)
        {
            SetBkMode(dc,TRANSPARENT);
            SetTextColor(dc,RGB_W32(226,234,247));
            TextOutA(dc,10,bottom+5,label,str_len(label));
        }
    }
    EndPaint(window,&ps);
}

enum { OPEN_PDF=101, PREVIOUS, NEXT, ZOOM_OUT, ZOOM_IN, FIT, PRINT };
static LRESULT ViewerWndProc(HWND window,UINT message,WPARAM wp,LPARAM lp)
{
    switch(message)
    {
        case WM_CREATE:
        {
            static const char* labels[]={"Open PDF...", "Previous", "Next", "Zoom -", "Zoom +", "Fit", "Print"};
            for(int i=0;i<7;++i)
                CreateWindowExA(0,"BUTTON",labels[i],WS_CHILD|WS_VISIBLE,8+92*i,7,86,28,
                                window,(HMENU)(long long)(OPEN_PDF+i),0,0);
            return 0;
        }
        case WM_PAINT: paint_window(window);return 0;
        case WM_COMMAND:
            switch((int)(wp&65535))
            {
                case OPEN_PDF: open_dialog(window);break;
                case PREVIOUS: move_page(-1);break;
                case NEXT: move_page(1);break;
                case ZOOM_OUT: zoom(-1);break;
                case ZOOM_IN: zoom(1);break;
                case FIT: zoomFactor=100;panX=panY=0;break;
                case PRINT: if(document.count && !run_print(openPath)) notice="Could not start the print app.";break;
            }
            break;
        case WM_KEYDOWN:
            if(wp==VK_LEFT) move_page(-1);
            else if(wp==VK_RIGHT) move_page(1);
            else if(wp==VK_UP) panY-=48;
            else if(wp==VK_DOWN) panY+=48;
            else return DefWindowProcA(window,message,wp,lp);
            break;
        case WM_MOUSEWHEEL:
            panY+=(short)(wp>>16)>0 ? -48 : 48;
            break;
        case WM_SIZE: break;
        case WM_DESTROY:
            release_page();
            destroy_document(&document);
            DeleteObject(baseBrush);
            DeleteObject(barBrush);
            PostQuitMessage(0);
            return 0;
        default: return DefWindowProcA(window,message,wp,lp);
    }
    InvalidateRect(window,0,0);
    return 0;
}

void WinMainCRTStartup(void)
{
    baseBrush=CreateSolidBrush(BACKGROUND);
    barBrush=CreateSolidBrush(BAR_COLOR);
    WNDCLASSA wc={0};
    wc.lpfnWndProc=ViewerWndProc;
    wc.hbrBackground=baseBrush;
    wc.lpszClassName="JGPdfViewer";
    RegisterClassA(&wc);
    HWND window=CreateWindowExA(0,wc.lpszClassName,"PDF Viewer",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
                                CW_USEDEFAULT,CW_USEDEFAULT,810,650,0,0,0,0);
    if(!window) ExitProcess(1);
    const char* arg=GetCommandLineA();
    if(arg && *arg)
    {
        if(*arg=='"')
        {
            ++arg;
            while(*arg && *arg!='"') ++arg;
            if(*arg) ++arg;
        }
        else while(*arg && *arg!=' ') ++arg;
        while(*arg==' ') ++arg;
        if(*arg) load_file(arg);
    }
    ShowWindow(window,1);
    UpdateWindow(window);
    MSG message;
    while(GetMessageA(&message,0,0,0)>0)
    {
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }
    ExitProcess(0);
}
