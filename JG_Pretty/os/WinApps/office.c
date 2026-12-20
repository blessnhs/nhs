typedef unsigned short     WORD;
typedef unsigned int       DWORD;
typedef unsigned int       UINT;
typedef unsigned long long WPARAM;
typedef long long          LPARAM;
typedef long long          LRESULT;
typedef void* HANDLE; typedef void* HWND; typedef void* HDC;
typedef void* HINSTANCE; typedef void* HICON; typedef void* HCURSOR;
typedef void* HBRUSH; typedef void* HMENU; typedef void* HGDIOBJ;

#define DLLIMP __declspec(dllimport)
#define RGB_W32(r,g,b) ((DWORD)((r) | ((g) << 8) | ((b) << 16)))
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_COMMAND 0x0111
#define WS_OVERLAPPEDWINDOW 0x00CF0000U
#define WS_CHILD 0x40000000U
#define WS_VISIBLE 0x10000000U
#define ES_MULTILINE 0x0004U
#define CW_USEDEFAULT ((int)0x80000000)
#define GENERIC_READ  0x80000000U
#define GENERIC_WRITE 0x40000000U
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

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
    DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
    WORD nFileOffset; WORD nFileExtension; const char* lpstrDefExt;
    LPARAM lCustData; void* lpfnHook; const char* lpTemplateName;
} OPENFILENAMEA;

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
DLLIMP int     GetWindowTextA(HWND hwnd, char* buf, int maxLen);
DLLIMP HWND    SetFocus(HWND hwnd);
DLLIMP int     MessageBoxA(HWND hwnd, const char* text, const char* cap, UINT type);
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);
DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP int     GetOpenFileNameA(OPENFILENAMEA* ofn);
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);
DLLIMP HANDLE  CreateFileA(const char* name, DWORD acc, DWORD share, void* sec, DWORD disp, DWORD flg, HANDLE tmpl);
DLLIMP int     ReadFile(HANDLE h, void* buf, DWORD n, DWORD* rd, void* ov);
DLLIMP int     WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* wr, void* ov);
DLLIMP int     CloseHandle(HANDLE h);
DLLIMP void    ExitProcess(UINT code);



#include "img_decode.h"
DLLIMP DWORD GetFileSize(HANDLE, DWORD*);
DLLIMP int JG_WriteNewFile(const char*, const void*, DWORD);
DLLIMP char* GetCommandLineA(void);
DLLIMP LRESULT SendMessageA(HWND, UINT, WPARAM, LPARAM);
DLLIMP void* malloc(unsigned long long);
DLLIMP void free(void*);
DLLIMP void* memcpy(void*, const void*, unsigned long long);
DLLIMP void* memset(void*, int, unsigned long long);

#define LIMIT (32U * 1024 * 1024)
#define CAP 256
#define ROWS 14
#define LOCAL 0x04034b50U
#define CENTRAL 0x02014b50U
#define END 0x06054b50U

static DWORD get16(const img_u8* p) { return p[0] | ((DWORD)p[1] << 8); }
static DWORD get32(const img_u8* p) { return get16(p) | (get16(p + 2) << 16); }
static void set16(img_u8* p, DWORD n) { p[0] = (img_u8)n; p[1] = (img_u8)(n >> 8); }
static void set32(img_u8* p, DWORD n) { set16(p, n); set16(p + 2, n >> 16); }

static DWORD length(const char* text)
{
    DWORD n = 0;
    while (text[n]) ++n;
    return n;
}

static DWORD crc32(const img_u8* data, DWORD size)
{
    DWORD crc = ~0U;
    while (size--)
    {
        crc ^= *data++;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0U - (crc & 1)) & 0xedb88320U);
    }
    return ~crc;
}

static DWORD entry_size(const img_u8* e)
{
    return 46 + get16(e + 28) + get16(e + 30) + get16(e + 32);
}

static int parse(const img_u8* data, DWORD size, DWORD* start, DWORD* count)
{
    if (size < 22) return 0;
    DWORD max = size - 22;
    for (DWORD comment = 0; comment <= max && comment <= 65535; ++comment)
    {
        DWORD pos = max - comment;
        const img_u8* end = data + pos;
        if (get32(end) != END || get16(end + 20) != comment) continue;
        DWORD offset = get32(end + 16), n = get16(end + 10);
        if (get32(end + 4) || n == 65535 || get16(end + 8) != n ||
            offset > pos || get32(end + 12) != pos - offset) return 0;
        DWORD cursor = offset;
        for (DWORD i = 0; i < n; ++i)
        {
            const img_u8* e = data + cursor;
            if (pos - cursor < 46 || get32(e) != CENTRAL || !get16(e + 28) ||
                get16(e + 34) || entry_size(e) > pos - cursor) return 0;
            cursor += entry_size(e);
        }
        if (cursor != pos) return 0;
        *start = offset;
        *count = n;
        return 1;
    }
    return 0;
}



DLLIMP HDC BeginPaint(HWND,void*);
DLLIMP int EndPaint(HWND,const void*);
DLLIMP int InvalidateRect(HWND,const RECT*,int);
DLLIMP int FillRect(HDC,const RECT*,HBRUSH);
DLLIMP int DeleteObject(HGDIOBJ);
DLLIMP DWORD SetTextColor(HDC,DWORD);
DLLIMP int SetBkMode(HDC,int);
DLLIMP int TextOutA(HDC,int,int,const char*,int);
DLLIMP int ShowWindow(HWND,int);
DLLIMP int DestroyWindow(HWND);

typedef struct { HDC dc; int erase; RECT rect; int restore,update; unsigned char reserved[32]; } Paint;
typedef struct { const img_u8* data; DWORD bytes; } Part;
typedef struct { const img_u8 *p,*end; } Span;
typedef struct { Span name, attributes, text; int closing; } Xml;
typedef struct { char* data; DWORD length,capacity; int failed; } Buffer;

#define WORD_CAP 8192
#define CELL_CAP 96
#define SHEET_ROWS 128
#define SHEET_COLS 26
#define VIEW_ROWS 13
#define VIEW_COLS 7
#define ROW_HEIGHT 24
#define COL_WIDTH 100
#define GRID_X 49
#define GRID_Y 110
#define WM_PAINT 0x000f
#define WM_CLOSE 0x0010
#define WM_KEYDOWN 0x0100
#define WM_LBUTTONDOWN 0x0201
#define MS_REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
#define PKG_REL "http://schemas.openxmlformats.org/package/2006/relationships"
#define PKG_TYPE "http://schemas.openxmlformats.org/package/2006/content-types"
#define WORD_NS "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
#define SHEET_NS "http://schemas.openxmlformats.org/spreadsheetml/2006/main"

static void append(Buffer* b,const char* data,DWORD count)
{
    if(b->failed || count>=b->capacity-b->length) {b->failed=1;return;}
    memcpy(b->data+b->length,data,count);
    b->length+=count;
    b->data[b->length]=0;
}

static void literal(Buffer* b,const char* text) {append(b,text,length(text));}

static int ascii_space(int c) {return c==' ' || c=='\t' || c=='\r' || c=='\n';}

static int span_equal(Span s,const char* name)
{
    if(!s.p || (DWORD)(s.end-s.p)!=length(name)) return 0;
    while(s.p<s.end) if(*s.p++!=(img_u8)*name++) return 0;
    return 1;
}

static int span_same(Span a,Span b)
{
    if(!a.p || !b.p || a.end-a.p!=b.end-b.p) return 0;
    while(a.p<a.end) if(*a.p++!=*b.p++) return 0;
    return 1;
}

static Span local_name(Span name)
{
    for(const img_u8* p=name.p;p && p<name.end;++p) if(*p==':') name.p=p+1;
    return name;
}

static int consume(Span* data,const char* needle)
{
    DWORD n=length(needle);
    for(;data->p<data->end;++data->p)
    {
        if((DWORD)(data->end-data->p)<n) break;
        if(span_equal((Span){data->p,data->p+n},needle)) {data->p+=n;return 1;}
    }
    data->p=data->end;
    return 0;
}

static int tag(Span* s,Xml* x)
{
    while(s->p<s->end)
    {
        x->text=(Span){s->p,s->p};
        while(s->p<s->end && *s->p!='<') ++s->p;
        x->text.end=s->p;
        if(s->p==s->end) return 0;
        ++s->p;
        if(s->p==s->end) return 0;
        if(*s->p=='!' || *s->p=='?')
        {
            int c=*s->p++;
            if(c=='!' && s->end-s->p>=2 && s->p[0]=='-' && s->p[1]=='-')
            {
                s->p+=2;
                if(!consume(s,"-->")) return 0;
            }
            else if(!consume(s,c=='?' ? "?>" : ">")) return 0;
            continue;
        }
        x->closing=*s->p=='/';
        if(x->closing) ++s->p;
        const img_u8* name=s->p;
        while(s->p<s->end && !ascii_space(*s->p) && *s->p!='/' && *s->p!='>') ++s->p;
        x->name=local_name((Span){name,s->p});
        x->attributes.p=s->p;
        int quote=0;
        for(;s->p<s->end;++s->p)
        {
            int c=*s->p;
            if(quote) {if(c==quote) quote=0;}
            else if(c=='"' || c=='\'') quote=c;
            else if(c=='>') break;
        }
        if(s->p==s->end) return 0;
        x->attributes.end=s->p++;
        return x->name.end>x->name.p;
    }
    return 0;
}

static int at(Span s,const char* name) {return span_equal(s,name);}

static Span attr(Xml x,const char* key)
{
    Span a=x.attributes;
    while(a.p<a.end)
    {
        while(a.p<a.end && ascii_space(*a.p)) ++a.p;
        const img_u8* first=a.p;
        while(a.p<a.end && !ascii_space(*a.p) && *a.p!='=') ++a.p;
        Span name={first,a.p};
        while(a.p<a.end && ascii_space(*a.p)) ++a.p;
        if(a.p==a.end || *a.p++!='=') break;
        while(a.p<a.end && ascii_space(*a.p)) ++a.p;
        if(a.p==a.end || (*a.p!='"' && *a.p!='\'')) break;
        int quote=*a.p++;
        first=a.p;
        while(a.p<a.end && *a.p!=quote) ++a.p;
        if(a.p==a.end) break;
        Span value={first,a.p++};
        if(at(name,key)) return value;
    }
    return (Span){0,0};
}

static int self_closing(Xml x)
{
    return x.attributes.p<x.attributes.end && x.attributes.end[-1]=='/';
}

static unsigned entity(Span name)
{
    if(at(name,"amp")) return '&';
    if(at(name,"lt")) return '<';
    if(at(name,"gt")) return '>';
    if(at(name,"quot")) return '"';
    if(at(name,"apos")) return '\'';
    if(name.p==name.end || *name.p++!='#') return 0;
    unsigned base=10, value=0;
    if(name.p<name.end && *name.p=='x') {base=16;++name.p;}
    while(name.p<name.end)
    {
        unsigned c=*name.p++, digit=c>='0' && c<='9' ? c-'0' :
            c>='a' && c<='f' ? c-'a'+10 : c>='A' && c<='F' ? c-'A'+10 : 16U;
        if(digit>=base || value>0x10ffff/base) return 0;
        value=value*base+digit;
    }
    return value<=0x10ffff ? value : 0;
}

static void utf8(Buffer* b,unsigned c)
{
    char bytes[4];
    DWORD count;
    if(!c || (c>=0xd800 && c<=0xdfff) || c>0x10ffff) c='?';
    if(c<0x80) {bytes[0]=(char)c;count=1;}
    else if(c<0x800) {bytes[0]=(char)(0xc0|(c>>6));bytes[1]=(char)(0x80|(c&63));count=2;}
    else if(c<0x10000)
    {bytes[0]=(char)(0xe0|(c>>12));bytes[1]=(char)(0x80|((c>>6)&63));bytes[2]=(char)(0x80|(c&63));count=3;}
    else
    {bytes[0]=(char)(0xf0|(c>>18));bytes[1]=(char)(0x80|((c>>12)&63));bytes[2]=(char)(0x80|((c>>6)&63));bytes[3]=(char)(0x80|(c&63));count=4;}
    append(b,bytes,count);
}

static void text_value(Buffer* b,Span s)
{
    for(;s.p && s.p<s.end;++s.p)
    {
        if(*s.p=='&')
        {
            const img_u8* end=s.p+1;
            while(end<s.end && end-s.p<=16 && *end!=';') ++end;
            if(end<s.end && *end==';')
            {
                utf8(b,entity((Span){s.p+1,end}));
                s.p=end;
                continue;
            }
        }
        if(*s.p) append(b,(const char*)s.p,1);
    }
}

static void escape(Buffer* b,const char* text,DWORD n)
{
    for(DWORD i=0;i<n;++i)
    {
        unsigned char c=(unsigned char)text[i];
        if(c=='&') literal(b,"&amp;");
        else if(c=='<') literal(b,"&lt;");
        else if(c=='>') literal(b,"&gt;");
        else if(c=='"') literal(b,"&quot;");
        else if(c=='\'' ) literal(b,"&apos;");
        else if(c>=32 || c=='\t' || c=='\n' || c=='\r') append(b,text+i,1);
    }
}

static img_u8* read_package(const char* path,DWORD* size)
{
    HANDLE file=CreateFileA(path,GENERIC_READ,1,0,OPEN_EXISTING,0x08000000U,0);
    if(file==INVALID_HANDLE_VALUE) return 0;
    DWORD high=0,got=0;
    *size=GetFileSize(file,&high);
    img_u8* data=!high && *size && *size<=LIMIT ? malloc(*size):0;
    if(data && (!ReadFile(file,data,*size,&got,0) || got!=*size)) {free(data);data=0;}
    CloseHandle(file);
    return data;
}

typedef struct { const img_u8* data; DWORD central,count; } Package;

static img_u8* read_part(const Package* pkg,const char* path,DWORD* size)
{
    const img_u8* e=pkg->data+pkg->central;
    for(DWORD i=0;i<pkg->count;++i,e+=entry_size(e))
    {
        if(!at((Span){e+46,e+46+get16(e+28)},path)) continue;
        DWORD offset=get32(e+42),packed=get32(e+20),plain=get32(e+24),method=get16(e+10);
        if((get16(e+8)&~0x080eU) || plain>4*1024*1024 || offset>pkg->central ||
           pkg->central-offset<30) return 0;
        const img_u8* local=pkg->data+offset;
        DWORD h=30+get16(local+26)+get16(local+28);
        if(get32(local)!=LOCAL || get16(local+8)!=method || h>pkg->central-offset ||
           packed>pkg->central-offset-h) return 0;
        const img_u8* raw=local+h;
        img_u8* output=0;
        DWORD received=0;
        if(method==8)
        {
            if(!img_inflate_raw(raw,packed,&output,&received,plain?plain:1)) return 0;
        }
        else if (method==0 && packed==plain)
        {
            output=malloc(plain?plain:1);
            if(output) memcpy(output,raw,plain);
            received=plain;
        }
        if(!output || received!=plain || crc32(output,received)!=get32(e+16))
        {
            if(output) free(output);
            return 0;
        }
        *size=received;
        return output;
    }
    return 0;
}

typedef struct { const char* name; const char* text; } OutputPart;

static int write_package(const char* path,const OutputPart* parts,unsigned count)
{
    if(count>8) return 0;
    DWORD offsets[8],size=22;
    for(unsigned i=0;i<count;++i) size+=76+2*length(parts[i].name)+length(parts[i].text);
    img_u8* zip=malloc(size);
    if(!zip) return 0;
    memset(zip,0,size);
    DWORD cursor=0;
    for(unsigned i=0;i<count;++i)
    {
        offsets[i]=cursor;
        DWORD n=length(parts[i].name), bytes=length(parts[i].text);
        img_u8* local=zip+cursor;
        set32(local,LOCAL);
        set16(local+4,20);
        set16(local+12,33);
        set32(local+14,crc32((const img_u8*)parts[i].text,bytes));
        set32(local+18,bytes);set32(local+22,bytes);set16(local+26,n);
        memcpy(local+30,parts[i].name,n);
        memcpy(local+30+n,parts[i].text,bytes);
        cursor+=30+n+bytes;
    }
    DWORD start=cursor;
    for(unsigned i=0;i<count;++i)
    {
        DWORD n=length(parts[i].name);
        img_u8* central=zip+cursor;
        set32(central,CENTRAL);
        set16(central+4,20);set16(central+6,20);
        memcpy(central+8,zip+offsets[i]+6,24);
        set32(central+42,offsets[i]);
        memcpy(central+46,parts[i].name,n);
        cursor+=46+n;
    }
    img_u8* end=zip+cursor;
    set32(end,END);
    set16(end+8,count);set16(end+10,count);
    set32(end+12,cursor-start);set32(end+16,start);
    int ok=JG_WriteNewFile(path,zip,size);
    free(zip);
    return ok;
}

typedef struct { char text[CELL_CAP]; char type; } Cell;
static Cell* cells;
static unsigned selectedRow,selectedCol,firstRow,firstCol;
static char word[WORD_CAP];
static int sheetMode,dirty;
static HWND wordEdit,cellEdit,address,status;
static HBRUSH baseBrush,gridBrush,selectedBrush,headerBrush;
static const char* modeStatus="New Word document. Save as a new DOCX file.";

static int decimal(Span s,unsigned* result)
{
    unsigned n=0;
    if(!s.p || s.p==s.end) return 0;
    for(;s.p<s.end;++s.p)
    {
        if(*s.p<'0' || *s.p>'9' || n>1000000) return 0;
        n=n*10+(*s.p-'0');
    }
    *result=n;
    return 1;
}

static int cell_reference(Span s,unsigned* row,unsigned* col)
{
    unsigned c=0,r;
    if(!s.p) return 0;
    while(s.p<s.end && *s.p>='A' && *s.p<='Z')
    {
        c=26*c+(*s.p++-'A'+1);
        if(c>SHEET_COLS) return 0;
    }
    if(!c || !decimal(s,&r) || !r || r>SHEET_ROWS) return 0;
    *col=c-1;*row=r-1;
    return 1;
}

static int parse_word(Span xml,char* out)
{
    Buffer b={out,0,WORD_CAP,0};
    Xml x;
    int body=0,inText=0,paragraph=0;
    out[0]=0;
    while(tag(&xml,&x))
    {
        if(inText) text_value(&b,x.text);
        if(at(x.name,"body")) body=!x.closing;
        if(!body) continue;
        if(at(x.name,"p") && !x.closing)
        {
            if(paragraph++) literal(&b,"\n");
        }
        else if(at(x.name,"t")) inText=!x.closing&&!self_closing(x);
        else if(at(x.name,"tab") && !x.closing) literal(&b,"\t");
        else if((at(x.name,"br") || at(x.name,"cr")) && !x.closing) literal(&b,"\n");
        if(b.failed) return 0;
    }
    return paragraph>0;
}

#define SHARED_CAP 4096
typedef struct { char text[CELL_CAP]; int overflow; } Shared;

static unsigned parse_shared(Span xml,Shared* strings)
{
    Xml x;
    Buffer b={0};
    unsigned count=0;
    int active=0,inText=0;
    while(tag(&xml,&x))
    {
        if(active && inText) text_value(&b,x.text);
        if(at(x.name,"si"))
        {
            if(!x.closing)
            {
                if(count>=SHARED_CAP) break;
                active=1;
                b=(Buffer){strings[count].text,0,CELL_CAP,0};
                if(self_closing(x)) {++count;active=0;}
            }
            else if(active)
            {
                strings[count++].overflow=b.failed;
                active=0;
            }
        }
        else if(active && at(x.name,"t")) inText=!x.closing&&!self_closing(x);
    }
    return count;
}

static int parse_sheet(Span xml,Cell* result,const Shared* strings,unsigned stringCount)
{
    Xml x;
    Buffer b={0};
    Cell* cell=0;
    int inContent=0,hasFormula=0,begin=0;
    char type='s';
    unsigned row=0,col=0;
    while(tag(&xml,&x))
    {
        if(inContent && cell) text_value(&b,x.text);
        if(at(x.name,"sheetData")) begin=1;
        if(at(x.name,"c"))
        {
            if(!x.closing)
            {
                if(!cell_reference(attr(x,"r"),&row,&col)) return 0;
                cell=&result[row*SHEET_COLS+col];
                memset(cell,0,sizeof(*cell));
                Span t=attr(x,"t");
                type=at(t,"s")?'S':at(t,"inlineStr")?'s':at(t,"b")?'b':
                    (!t.p || at(t,"n"))?'n':'s';
                cell->type=type;
                b=(Buffer){cell->text,0,CELL_CAP,0};
                hasFormula=inContent=0;
                if(self_closing(x)) cell=0;
            }
            else if(cell)
            {
                if(b.failed) return 0;
                if(type=='S' && !hasFormula)
                {
                    Span number={(img_u8*)cell->text,(img_u8*)cell->text+b.length};
                    unsigned n;
                    if(!decimal(number,&n) || n>=stringCount || strings[n].overflow) return 0;
                    memcpy(cell->text,strings[n].text,CELL_CAP);
                    cell->type='s';
                }
                cell=0;inContent=0;
            }
            continue;
        }
        if(!cell) continue;
        if(at(x.name,"f"))
        {
            if(!x.closing)
            {
                b.length=0;cell->text[0]=0;
                literal(&b,"=");
                hasFormula=1;cell->type='f';
            }
            inContent=!x.closing&&!self_closing(x);
        }
        else if(!hasFormula && (at(x.name,"v") || at(x.name,"t")))
            inContent=!x.closing&&!self_closing(x);
    }
    return begin && !cell;
}

static int first_sheet_path(const Package* pkg,char* out,unsigned* count)
{
    DWORD n=0,m=0;
    img_u8* book=read_part(pkg,"xl/workbook.xml",&n);
    img_u8* rels=read_part(pkg,"xl/_rels/workbook.xml.rels",&m);
    int ok=0;
    *count=0;
    if(book && rels)
    {
        Span xml={book,book+n},id={0,0};
        Xml x;
        while(tag(&xml,&x))
            if(!x.closing && at(x.name,"sheet"))
            {
                if(!(*count)++) id=attr(x,"r:id");
            }
        xml=(Span){rels,rels+m};
        while(id.p && tag(&xml,&x))
        {
            if(x.closing || !at(x.name,"Relationship") || !span_same(attr(x,"Id"),id)) continue;
            Span target=attr(x,"Target");
            if(!target.p || target.p==target.end || at(attr(x,"TargetMode"),"External")) break;
            DWORD prefixLength=0;
            if(*target.p=='/') ++target.p;
            else {memcpy(out,"xl/",3);prefixLength=3;}
            DWORD size=(DWORD)(target.end-target.p);
            if(size+prefixLength>=CAP) break;
            memcpy(out+prefixLength,target.p,size);
            out[prefixLength+size]=0;
            ok=1;
            break;
        }
    }
    if(book) free(book);
    if(rels) free(rels);
    return ok;
}

static int load_sheet(const Package* pkg,Cell* result,unsigned* sheetCount)
{
    char path[CAP];
    if(!first_sheet_path(pkg,path,sheetCount)) return 0;
    DWORD bytes=0;
    img_u8* sheet=read_part(pkg,path,&bytes);
    if(!sheet) return 0;
    DWORD sharedBytes=0;
    img_u8* shared=read_part(pkg,"xl/sharedStrings.xml",&sharedBytes);
    Shared* table=shared ? malloc(SHARED_CAP*sizeof(*table)) : 0;
    unsigned count=0;
    if(table)
    {
        memset(table,0,SHARED_CAP*sizeof(*table));
        count=parse_shared((Span){shared,shared+sharedBytes},table);
    }
    int ok=(!shared || table) && parse_sheet((Span){sheet,sheet+bytes},result,table,count);
    if(table) free(table);
    if(shared) free(shared);
    free(sheet);
    return ok;
}

static const char* relationships=
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"" PKG_REL "\">";
static const char* contentTypes=
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"" PKG_TYPE "\">"
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
    "<Default Extension=\"xml\" ContentType=\"application/xml\"/>";
static const char* wordType=
    "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/></Types>";
static const char* sheetType=
    "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
    "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/></Types>";

static int save_word(const char* path,const char* text)
{
    DWORD cap=WORD_CAP*64;
    char* xml=malloc(cap);
    if(!xml) return 0;
    Buffer doc={xml,0,cap,0};
    literal(&doc,"<?xml version=\"1.0\" encoding=\"UTF-8\"?><w:document xmlns:w=\"" WORD_NS "\"><w:body>");
    for(const char* start=text;;)
    {
        const char* end=start;
        while(*end && *end!='\n') ++end;
        literal(&doc,"<w:p><w:r><w:t xml:space=\"preserve\">");
        escape(&doc,start,(DWORD)(end-start));
        literal(&doc,"</w:t></w:r></w:p>");
        if(!*end) break;
        start=end+1;
    }
    literal(&doc,"</w:body></w:document>");
    char types[768],rels[440];
    Buffer ct={types,0,sizeof(types),0},r={rels,0,sizeof(rels),0};
    literal(&ct,contentTypes);literal(&ct,wordType);
    literal(&r,relationships);
    literal(&r,"<Relationship Id=\"rId1\" Type=\"" MS_REL "officeDocument\" Target=\"word/document.xml\"/></Relationships>");
    OutputPart parts[]={{"[Content_Types].xml",types},{"_rels/.rels",rels},{"word/document.xml",xml}};
    int ok=!doc.failed && !ct.failed && !r.failed && write_package(path,parts,3);
    free(xml);
    return ok;
}

static int numeric(const char* s)
{
    if(*s=='-' || *s=='+') ++s;
    int digits=0;
    while(*s>='0' && *s<='9') {++digits;++s;}
    if(*s=='.') {++s;while(*s>='0' && *s<='9') {++digits;++s;}}
    if(!digits) return 0;
    if(*s=='e'||*s=='E')
    {
        ++s;
        if(*s=='+'||*s=='-') ++s;
        digits=0;
        while(*s>='0' && *s<='9') {++digits;++s;}
    }
    return digits && !*s;
}

static int save_sheet(const char* path)
{
    DWORD cap=SHEET_ROWS*SHEET_COLS*(CELL_CAP*6+64)+2048;
    char* text=malloc(cap);
    if(!text) return 0;
    Buffer xml={text,0,cap,0};
    literal(&xml,"<?xml version=\"1.0\" encoding=\"UTF-8\"?><worksheet xmlns=\"" SHEET_NS "\"><sheetData>");
    for(unsigned row=0;row<SHEET_ROWS;++row)
    {
        int hasRow=0;
        for(unsigned col=0;col<SHEET_COLS;++col)
        {
            Cell* c=&cells[row*SHEET_COLS+col];
            if(!c->text[0]) continue;
            char markup[80];
            if(!hasRow)
            {
                wsprintfA(markup,"<row r=\"%u\">",row+1);
                literal(&xml,markup);
                hasRow=1;
            }
            wsprintfA(markup,"<c r=\"%c%u\"", 'A'+col,row+1);
            literal(&xml,markup);
            if(c->type=='f' && c->text[1])
            {literal(&xml,"><f>");escape(&xml,c->text+1,length(c->text+1));literal(&xml,"</f></c>");}
            else if((c->type=='n' && numeric(c->text)) || c->type=='b')
            {
                literal(&xml,c->type=='b'?" t=\"b\"><v>":"><v>");
                escape(&xml,c->text,length(c->text));
                literal(&xml,"</v></c>");
            }
            else
            {
                literal(&xml," t=\"inlineStr\"><is><t xml:space=\"preserve\">");
                escape(&xml,c->text,length(c->text));
                literal(&xml,"</t></is></c>");
            }
        }
        if(hasRow) literal(&xml,"</row>");
    }
    literal(&xml,"</sheetData></worksheet>");
    char types[768],root[440],sheetRels[440];
    Buffer ct={types,0,sizeof(types),0},r={root,0,sizeof(root),0},sr={sheetRels,0,sizeof(sheetRels),0};
    literal(&ct,contentTypes);literal(&ct,sheetType);
    literal(&r,relationships);
    literal(&r,"<Relationship Id=\"rId1\" Type=\"" MS_REL "officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
    literal(&sr,relationships);
    literal(&sr,"<Relationship Id=\"rId1\" Type=\"" MS_REL "worksheet\" Target=\"worksheets/sheet1.xml\"/></Relationships>");
    const char* book="<?xml version=\"1.0\" encoding=\"UTF-8\"?><workbook xmlns=\"" SHEET_NS
                     "\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                     "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
    OutputPart parts[]={{"[Content_Types].xml",types},{"_rels/.rels",root},{"xl/workbook.xml",book},
                        {"xl/_rels/workbook.xml.rels",sheetRels},{"xl/worksheets/sheet1.xml",text}};
    int ok=!xml.failed && !ct.failed && !r.failed && !sr.failed && write_package(path,parts,5);
    free(text);
    return ok;
}

#include "utf8_euckr.h"

#if defined(SHEET_APP)
#define APP_NAME "Sheet Editor"
#define FILE_SUFFIX ".xlsx"
#else
#define APP_NAME "Document Editor"
#define FILE_SUFFIX ".docx"
#endif

static char wordDisplay[WORD_CAP],lastWord[WORD_CAP],lastCell[CELL_CAP];
static char cellDisplay[CELL_CAP];
static unsigned pagesShown;
static int equal_text(const char* a,const char* b)
{
    while(*a && *a==*b) {++a;++b;}
    return *a==*b;
}

static int ends_ext(const char* name,const char* extension)
{
    DWORD len=length(name),n=length(extension);
    if(len<n) return 0;
    name+=len-n;
    for(;*extension;++extension,++name)
    {
        char c=*name;
        if(c>='A' && c<='Z') c=(char)(c-'A'+'a');
        if(c!=*extension) return 0;
    }
    return 1;
}

static int from_display(const char* source,char* out,DWORD cap)
{
    Buffer b={out,0,cap,0};
    out[0]=0;
    while(*source)
    {
        unsigned c=(unsigned char)*source++;
        if(c<128) utf8(&b,c);
        else if(jg_euckr_is_lead((unsigned char)c) && *source)
        {
            unsigned pair=(c<<8)|(unsigned char)*source++;
            unsigned unicode=jg_euckr_to_ucs((unsigned short)pair);
            if(!unicode) return 0;
            utf8(&b,unicode);
        }
        else return 0;
    }
    return !b.failed;
}

static void word_to_display(const char* source,char* out,DWORD cap)
{
    DWORD i=0,o=0,n=length(source);
    while(i<n && o+1<cap)
    {
        unsigned char c=(unsigned char)source[i];
        if(c<128) {out[o++]=source[i++];continue;}
        char encoded[4];
        int consumed=0;
        int bytes=jg_utf8_step_to_euckr(source+i,n-i,encoded,sizeof(encoded),&consumed);
        if(bytes<=0 || consumed<=0) {out[o++]='?';++i;continue;}
        if(o+(DWORD)bytes>=cap) break;
        memcpy(out+o,encoded,(DWORD)bytes);
        o+=(DWORD)bytes;
        i+=(DWORD)consumed;
    }
    out[o]=0;
}

static void update_cell(void)
{
    char label[40];
    wsprintfA(label,"Cell %c%u",'A'+selectedCol,selectedRow+1);
    SetWindowTextA(address,label);
    const char* value=cells[selectedRow*SHEET_COLS+selectedCol].text;
    jg_utf8_to_euckr_copy(value,length(value),cellDisplay,sizeof(cellDisplay));
    memcpy(lastCell,cellDisplay,length(cellDisplay)+1);
    SetWindowTextA(cellEdit,cellDisplay);
}

static int commit_cell(void)
{
    GetWindowTextA(cellEdit,cellDisplay,sizeof(cellDisplay));
    if(equal_text(cellDisplay,lastCell)) return 1;
    char text[CELL_CAP];
    if(!from_display(cellDisplay,text,sizeof(text)))
    {
        SetWindowTextA(status,"Cell is too long or contains unsupported characters.");
        return 0;
    }
    Cell* cell=&cells[selectedRow*SHEET_COLS+selectedCol];
    memcpy(cell->text,text,length(text)+1);
    cell->type=text[0]=='=' && text[1] ? 'f' : numeric(text) ? 'n' : 's';
    memcpy(lastCell,cellDisplay,length(cellDisplay)+1);
    dirty=1;
    SetWindowTextA(status,"Cell updated. Save Copy writes a new XLSX.");
    return 1;
}

static void set_selected(unsigned row,unsigned col)
{
    if(!commit_cell()) return;
    selectedRow=row;
    selectedCol=col;
    if(row<firstRow) firstRow=row;
    if(row>=firstRow+VIEW_ROWS) firstRow=row-(VIEW_ROWS-1);
    if(col<firstCol) firstCol=col;
    if(col>=firstCol+VIEW_COLS) firstCol=col-(VIEW_COLS-1);
    update_cell();
}

static void set_word(void)
{
    word_to_display(word,wordDisplay,sizeof(wordDisplay));
    memcpy(lastWord,wordDisplay,length(wordDisplay)+1);
    SetWindowTextA(wordEdit,wordDisplay);
}

static int current_changes(void)
{
    if(sheetMode)
    {
        GetWindowTextA(cellEdit,cellDisplay,sizeof(cellDisplay));
        return dirty || !equal_text(cellDisplay,lastCell);
    }
    GetWindowTextA(wordEdit,wordDisplay,sizeof(wordDisplay));
    return !equal_text(wordDisplay,lastWord);
}

static int discard_ok(HWND window)
{
    return !current_changes() ||
           MessageBoxA(window,"Discard changes that have not been saved?","Unsaved changes",0x24)==6;
}

static void reset_position(void)
{
    selectedRow=selectedCol=firstRow=firstCol=0;
    if(sheetMode) update_cell(); else set_word();
    dirty=0;
}

static void open_file(const char* path)
{
    if(!ends_ext(path,FILE_SUFFIX))
    {
        SetWindowTextA(status,"Choose a " FILE_SUFFIX " file.");
        return;
    }
    DWORD n=0;
    img_u8* data=read_package(path,&n);
    Package pkg={data,0,0};
    if(!data || !parse(data,n,&pkg.central,&pkg.count))
    {
        if(data) free(data);
        SetWindowTextA(status,"Cannot open this file. Use a ZIP32 Office document up to 32 MiB.");
        return;
    }
    int ok=0;
    if(sheetMode)
    {
        unsigned count=0;
        Cell* fresh=malloc(SHEET_ROWS*SHEET_COLS*sizeof(*fresh));
        if(fresh)
        {
            memset(fresh,0,SHEET_ROWS*SHEET_COLS*sizeof(*fresh));
            ok=load_sheet(&pkg,fresh,&count);
            if(ok)
            {
                free(cells);
                cells=fresh;
                pagesShown=count;
            }
            else free(fresh);
        }
        if(ok)
            modeStatus=pagesShown>1 ? "First worksheet only. Save Copy exports just this sheet." :
                                      "Worksheet opened. Save Copy exports values and formulas.";
    }
    else
    {
        DWORD size=0;
        img_u8* part=read_part(&pkg,"word/document.xml",&size);
        char* text=malloc(WORD_CAP);
        if(part && text && parse_word((Span){part,part+size},text))
        {
            memcpy(word,text,length(text)+1);
            ok=1;
        }
        if(part) free(part);
        if(text) free(text);
        if(ok) modeStatus="Body text opened. Save Copy exports plain paragraphs.";
    }
    free(data);
    if(ok)
    {
        reset_position();
        SetWindowTextA(status,modeStatus);
    }
    else SetWindowTextA(status,sheetMode ?
        "Cannot open worksheet. Supported range is A1:Z128 with short cell values." :
        "Cannot open document body. The text limit is 8 KiB.");
}

static int pick(HWND window,char* path,int save)
{
    OPENFILENAMEA args={0};
    args.lStructSize=sizeof(args);
    args.hwndOwner=window;
    args.lpstrFile=path;
    args.nMaxFile=CAP;
    args.lpstrDefExt=&FILE_SUFFIX[1];
    args.lpstrTitle=save?"Save a new copy":"Open Office document";
    return save ? GetSaveFileNameA(&args) : GetOpenFileNameA(&args);
}

static void save_copy(HWND window)
{
    if(sheetMode && !commit_cell()) return;
    if(!sheetMode)
    {
        GetWindowTextA(wordEdit,wordDisplay,sizeof(wordDisplay));
        if(!equal_text(lastWord,wordDisplay))
        {
            char* fresh=malloc(WORD_CAP);
            if(!fresh || !from_display(wordDisplay,fresh,WORD_CAP))
            {
                if(fresh) free(fresh);
                SetWindowTextA(status,"Text contains unsupported characters or exceeds 8 KiB.");
                return;
            }
            memcpy(word,fresh,length(fresh)+1);
            free(fresh);
        }
    }
    char path[CAP]={0};
    if(!pick(window,path,1)) return;
    if(!ends_ext(path,FILE_SUFFIX))
    {
        DWORD n=length(path),suffix=length(FILE_SUFFIX);
        if(n+suffix>=CAP) {SetWindowTextA(status,"Destination path is too long.");return;}
        memcpy(path+n,FILE_SUFFIX,suffix+1);
    }
    int ok=sheetMode ? save_sheet(path) : save_word(path,word);
    if(ok)
    {
        if(!sheetMode) memcpy(lastWord,wordDisplay,length(wordDisplay)+1);
        dirty=0;
        SetWindowTextA(status,"Saved a new Office file.");
    }
    else SetWindowTextA(status,"Save failed. Choose a new filename on a writable drive.");
}

static void paint_grid(HWND window)
{
    Paint paint;
    HDC dc=BeginPaint(window,&paint);
    if(dc)
    {
        const int top=GRID_Y;
        RECT head={GRID_X-38,top-ROW_HEIGHT,GRID_X+VIEW_COLS*COL_WIDTH,top};
        FillRect(dc,&head,headerBrush);
        SetBkMode(dc,1);
        SetTextColor(dc,RGB_W32(237,244,252));
        for(unsigned col=0;col<VIEW_COLS && firstCol+col<SHEET_COLS;++col)
        {
            char letter=(char)('A'+firstCol+col);
            TextOutA(dc,GRID_X+col*COL_WIDTH+44,top-19,&letter,1);
        }
        for(unsigned row=0;row<VIEW_ROWS && firstRow+row<SHEET_ROWS;++row)
        {
            int y=top+row*ROW_HEIGHT;
            RECT number={GRID_X-38,y,GRID_X-1,y+ROW_HEIGHT-1};
            FillRect(dc,&number,headerBrush);
            char label[12];
            int n=wsprintfA(label,"%u",firstRow+row+1);
            SetTextColor(dc,RGB_W32(237,244,252));
            TextOutA(dc,GRID_X-34,y+4,label,n);
            for(unsigned col=0;col<VIEW_COLS && firstCol+col<SHEET_COLS;++col)
            {
                int x=GRID_X+col*COL_WIDTH;
                int selected=selectedRow==firstRow+row && selectedCol==firstCol+col;
                RECT rect={x,y,x+COL_WIDTH-1,y+ROW_HEIGHT-1};
                FillRect(dc,&rect,selected?selectedBrush:gridBrush);
                const char* value=cells[(firstRow+row)*SHEET_COLS+firstCol+col].text;
                char shown[12];
                jg_utf8_to_euckr_copy(value,length(value),shown,sizeof(shown));
                SetTextColor(dc,RGB_W32(18,32,50));
                TextOutA(dc,x+5,y+4,shown,length(shown));
            }
        }
    }
    EndPaint(window,&paint);
}

enum { NEW_FILE=101,OPEN_FILE,SAVE_COPY,APPLY_CELL,UP_ROWS,DOWN_ROWS,LEFT_COLS,RIGHT_COLS };
static HWND button(HWND owner,const char* label,int x,int y,int width,int id)
{
    return CreateWindowExA(0,"BUTTON",label,WS_CHILD|WS_VISIBLE,x,y,width,25,
                           owner,(HMENU)(long long)id,0,0);
}

static LRESULT OfficeProc(HWND window,UINT message,WPARAM wp,LPARAM lp)
{
    if(message==WM_CREATE)
    {
        button(window,"New",10,8,68,NEW_FILE);
        button(window,"Open...",85,8,79,OPEN_FILE);
        button(window,"Save Copy...",171,8,106,SAVE_COPY);
        if(sheetMode)
        {
            button(window,"Rows up",300,8,78,UP_ROWS);
            button(window,"Rows down",385,8,89,DOWN_ROWS);
            button(window,"Columns <",482,8,88,LEFT_COLS);
            button(window,"Columns >",577,8,88,RIGHT_COLS);
            address=CreateWindowExA(0,"STATIC","Cell A1",WS_CHILD|WS_VISIBLE,10,46,92,25,window,(HMENU)201,0,0);
            cellEdit=CreateWindowExA(0,"EDIT","",WS_CHILD|WS_VISIBLE,108,44,478,28,window,(HMENU)202,0,0);
            button(window,"Apply",594,45,76,APPLY_CELL);
        }
        else
            wordEdit=CreateWindowExA(0,"EDIT","",WS_CHILD|WS_VISIBLE|ES_MULTILINE,
                                     10,43,738,378,window,(HMENU)200,0,0);
        status=CreateWindowExA(0,"STATIC",modeStatus,WS_CHILD|WS_VISIBLE,10,430,735,23,
                               window,(HMENU)203,0,0);
        return 0;
    }
    if(message==WM_PAINT && sheetMode) {paint_grid(window);return 0;}
    if(message==WM_LBUTTONDOWN && sheetMode)
    {
        int x=(short)lp-GRID_X,y=(short)(lp>>16)-GRID_Y;
        if(x>=0 && x<VIEW_COLS*COL_WIDTH && y>=0 && y<VIEW_ROWS*ROW_HEIGHT)
        {
            unsigned row=firstRow+y/ROW_HEIGHT,col=firstCol+x/COL_WIDTH;
            if(row<SHEET_ROWS && col<SHEET_COLS) set_selected(row,col);
            InvalidateRect(window,0,0);
        }
        return 0;
    }
    if(message==WM_KEYDOWN && sheetMode && wp==13)
    {
        commit_cell();
        InvalidateRect(window,0,0);
        return 0;
    }
    if(message==WM_COMMAND)
    {
        switch((int)(wp&65535))
        {
            case NEW_FILE:
                if(discard_ok(window))
                {
                    if(sheetMode) memset(cells,0,SHEET_ROWS*SHEET_COLS*sizeof(*cells));
                    else word[0]=0;
                    reset_position();
                    SetWindowTextA(status,"New document.");
                }
                break;
            case OPEN_FILE:
                if(discard_ok(window))
                {
                    char path[CAP]={0};
                    if(pick(window,path,0)) open_file(path);
                }
                break;
            case SAVE_COPY: save_copy(window);break;
            case APPLY_CELL: if(sheetMode) commit_cell();break;
            case UP_ROWS:
                set_selected(selectedRow>=VIEW_ROWS?selectedRow-VIEW_ROWS:0,selectedCol);break;
            case DOWN_ROWS:
                set_selected(selectedRow+VIEW_ROWS<SHEET_ROWS?selectedRow+VIEW_ROWS:SHEET_ROWS-1,selectedCol);break;
            case LEFT_COLS:
                set_selected(selectedRow,selectedCol>=VIEW_COLS?selectedCol-VIEW_COLS:0);break;
            case RIGHT_COLS:
                set_selected(selectedRow,selectedCol+VIEW_COLS<SHEET_COLS?selectedCol+VIEW_COLS:SHEET_COLS-1);break;
        }
        if(sheetMode) InvalidateRect(window,0,0);
        return 0;
    }
    if(message==WM_CLOSE)
    {
        if(discard_ok(window)) DestroyWindow(window);
        return 0;
    }
    if(message==WM_DESTROY)
    {
        if(cells) free(cells);
        if(gridBrush) DeleteObject(gridBrush);
        if(selectedBrush) DeleteObject(selectedBrush);
        if(headerBrush) DeleteObject(headerBrush);
        if(baseBrush) DeleteObject(baseBrush);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window,message,wp,lp);
}

void WinMainCRTStartup(void)
{
#if defined(SHEET_APP)
    sheetMode=1;
    cells=malloc(SHEET_ROWS*SHEET_COLS*sizeof(*cells));
    if(!cells) ExitProcess(1);
    memset(cells,0,SHEET_ROWS*SHEET_COLS*sizeof(*cells));
    modeStatus="New sheet. Select a cell, enter a value or formula, then click Apply.";
    gridBrush=CreateSolidBrush(RGB_W32(251,253,255));
    selectedBrush=CreateSolidBrush(RGB_W32(169,220,237));
    headerBrush=CreateSolidBrush(RGB_W32(35,69,83));
#endif
    baseBrush=CreateSolidBrush(RGB_W32(217,228,235));
    WNDCLASSA wc={0};
    wc.lpfnWndProc=OfficeProc;
    wc.hbrBackground=baseBrush;
    wc.lpszClassName="JGOfficeEditor";
    RegisterClassA(&wc);
    HWND window=CreateWindowExA(0,wc.lpszClassName,APP_NAME,WS_OVERLAPPEDWINDOW|WS_VISIBLE,
                                CW_USEDEFAULT,CW_USEDEFAULT,775,503,0,0,0,0);
    if(!window) ExitProcess(1);
    const char* arg=GetCommandLineA();
    if(arg && *arg)
    {
        while(*arg && *arg!=' ') ++arg;
        while(*arg==' ') ++arg;
        if(*arg) open_file(arg);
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
