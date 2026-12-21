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
DLLIMP void    PostQuitMessage(int code);
DLLIMP int     wsprintfA(char* out, const char* fmt, ...);
DLLIMP HBRUSH  CreateSolidBrush(DWORD color);
DLLIMP int     GetSaveFileNameA(OPENFILENAMEA* ofn);
DLLIMP void    ExitProcess(UINT code);

DLLIMP unsigned long long SetTimer(HWND, unsigned long long, UINT, void*);
DLLIMP int KillTimer(HWND, unsigned long long);
DLLIMP int GetSystemMetrics(int);
DLLIMP HDC GetDC(HWND);
DLLIMP int ReleaseDC(HWND,HDC);
DLLIMP HDC CreateCompatibleDC(HDC);
DLLIMP int DeleteDC(HDC);
DLLIMP HGDIOBJ SelectObject(HDC,HGDIOBJ);
DLLIMP int DeleteObject(HGDIOBJ);
DLLIMP int BitBlt(HDC,int,int,int,int,HDC,int,int,DWORD);
DLLIMP DWORD GetLogicalDrives(void);
DLLIMP UINT GetDriveTypeA(const char*);
DLLIMP HANDLE CreateFileA(const char*,DWORD,DWORD,void*,DWORD,DWORD,HANDLE);
DLLIMP int WriteFile(HANDLE,const void*,DWORD,DWORD*,void*);
DLLIMP int CloseHandle(HANDLE);
DLLIMP int DeleteFileA(const char*);
DLLIMP HINSTANCE ShellExecuteA(HWND,const char*,const char*,const char*,const char*,int);
DLLIMP void* malloc(unsigned long long);
DLLIMP void free(void*);

typedef unsigned char Byte;
typedef struct {
    WORD year,month,dayOfWeek,day,hour,minute,second,milliseconds;
} SystemTime;

typedef struct {
    DWORD size;
    int width,height;
    WORD planes,bits;
    DWORD compression,imageSize;
    int xPixelsPerMeter,yPixelsPerMeter;
    DWORD colorsUsed,colorsImportant;
} BitmapInfoHeader;

DLLIMP HBITMAP CreateDIBSection(HDC,const BitmapInfoHeader*,UINT,void**,HANDLE,DWORD);

DLLIMP void GetLocalTime(SystemTime*);

#define WM_TIMER 0x0113
#define PNG_LIMIT (32U * 1024 * 1024)
#define CAPTURE_TIMER 1
#define PATH_CAP 256
#define PNG_BLOCK 65535U
#define SRCCOPY 0x00cc0020U
#define CAPTUREBLT 0x40000000U
#define DRIVE_REMOVABLE 2
#define GENERIC_WRITE 0x40000000U
#define CREATE_NEW 1
#define FILE_ATTRIBUTE_NORMAL 0x80U
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

enum { CAPTURE_NOW=101,CAPTURE_DELAY,SAVE_PNG,OPEN_IMAGE };

static HWND status;
static Byte* capture;
static int width,height,pending;
static char savedPath[PATH_CAP];

static DWORD str_length(const char* text)
{
    DWORD n=0;
    while(text[n]) ++n;
    return n;
}

static void copy_bytes(Byte* out,const Byte* data,DWORD size)
{
    for(DWORD i=0;i<size;++i) out[i]=data[i];
}

static void be32(Byte* out,DWORD value)
{
    out[0]=(Byte)(value>>24);
    out[1]=(Byte)(value>>16);
    out[2]=(Byte)(value>>8);
    out[3]=(Byte)value;
}

static void chunk_crc(Byte* chunk,DWORD bytes,const DWORD* table)
{
    DWORD crc=~0U;
    for(DWORD i=0;i<bytes;++i)
        crc=table[(crc^chunk[i])&255U]^(crc>>8);
    be32(chunk+bytes,~crc);
}

typedef struct {
    Byte* data;
    DWORD capacity,length,bits;
    unsigned count;
    int full;
} BitWriter;

static void put_bits(BitWriter* writer,DWORD value,unsigned count)
{
    if(writer->full) return;
    writer->bits|=value<<writer->count;
    writer->count+=count;
    while(writer->count>=8)
    {
        if(writer->length==writer->capacity) {writer->full=1;return;}
        writer->data[writer->length++]=(Byte)writer->bits;
        writer->bits>>=8;
        writer->count-=8;
    }
}

static void fixed_symbol(BitWriter* writer,unsigned symbol)
{
    unsigned code,count;
    if(symbol<=143) {code=symbol+48;count=8;}
    else if(symbol<=255) {code=symbol-144+400;count=9;}
    else if(symbol<=279) {code=symbol-256;count=7;}
    else {code=symbol-280+192;count=8;}
    unsigned reversed=0;
    for(unsigned i=0;i<count;++i)
    {
        reversed=(reversed<<1)|(code&1);
        code>>=1;
    }
    put_bits(writer,reversed,count);
}

static void repeated_byte(BitWriter* writer,unsigned count)
{
    static const WORD base[]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,
                              51,59,67,83,99,115,131,163,195,227,258};
    unsigned index=28;
    while(count<base[index]) --index;
    fixed_symbol(writer,257+index);
    unsigned extra=index<8 || index==28 ? 0 : (index-4)/4;
    put_bits(writer,count-base[index],extra);
    put_bits(writer,0,5); /* Distance code 0 copies from the previous byte. */
}

static void adler_add(DWORD* a,DWORD* b,Byte value)
{
    *a+=value;
    if(*a>=65521) *a-=65521;
    *b+=*a;
    if(*b>=65521) *b-=65521;
}

/* PNG Sub filtering turns constant-color spans into repeated zero bytes. */
static DWORD encode_fixed(const Byte* rgb,DWORD pitch,int height,Byte* out,DWORD capacity)
{
    BitWriter writer={out+2,capacity-6,0,0,0,0};
    out[0]=0x78;out[1]=0x01;
    put_bits(&writer,3,3); /* Final block, fixed Huffman codes. */
    DWORD a=1,b=0;
    for(int y=0;y<height && !writer.full;++y,rgb+=pitch)
    {
        fixed_symbol(&writer,1);
        adler_add(&a,&b,1);
        Byte previous=1;
        for(DWORD x=0;x<pitch && !writer.full;)
        {
            Byte value=(Byte)(rgb[x]-(x>=3?rgb[x-3]:0));
            if(value!=previous)
            {
                fixed_symbol(&writer,value);
                adler_add(&a,&b,value);
                previous=value;
                ++x;
                continue;
            }
            unsigned run=0;
            while(x<pitch && run<258 && (Byte)(rgb[x]-(x>=3?rgb[x-3]:0))==value)
            {
                adler_add(&a,&b,value);
                ++x;++run;
            }
            if(run>=3) repeated_byte(&writer,run);
            else for(unsigned i=0;i<run;++i) fixed_symbol(&writer,value);
        }
    }
    fixed_symbol(&writer,256);
    if(writer.count) put_bits(&writer,0,8-writer.count);
    if(writer.full) return 0;
    be32(out+2+writer.length,(b<<16)|a);
    return writer.length+6;
}

static void encode_stored(const Byte* rgb,DWORD row,DWORD raw,Byte* out)
{
    *out++=0x78; *out++=0x01;
    DWORD offset=0,x=0,a=1,b=0;
    while(offset<raw)
    {
        DWORD count=raw-offset;
        if(count>PNG_BLOCK) count=PNG_BLOCK;
        WORD len=(WORD)count, inverse=(WORD)~len;
        *out++=(Byte)(offset+count==raw);
        *out++=(Byte)len; *out++=(Byte)(len>>8);
        *out++=(Byte)inverse; *out++=(Byte)(inverse>>8);
        for(DWORD i=0;i<count;++i)
        {
            Byte c=x ? *rgb++ : 0;
            *out++=c;
            if(++x==row) x=0;
            adler_add(&a,&b,c);
        }
        offset+=count;
    }
    be32(out,(b<<16)|a);
}

static Byte* encode_png(const Byte* rgb,int w,int h,DWORD* written)
{
    if(w<=0 || h<=0 || (unsigned long long)w*h*3>PNG_LIMIT) return 0;
    DWORD pitch=(DWORD)w*3;
    DWORD row=pitch+1;
    if((unsigned long long)row*h>PNG_LIMIT) return 0;
    DWORD raw=row*(DWORD)h;
    DWORD blockCount=(raw+PNG_BLOCK-1)/PNG_BLOCK;
    DWORD idatSize=2+raw+5*blockCount+4;
    DWORD total=57+idatSize;
    if(total>PNG_LIMIT) return 0;
    Byte* png=malloc(total);
    if(!png) return 0;
    DWORD table[256];
    for(DWORD i=0;i<256;++i)
    {
        DWORD c=i;
        for(int bit=0;bit<8;++bit) c=(c>>1)^((0U-(c&1U))&0xedb88320U);
        table[i]=c;
    }

    static const Byte signature[8]={137,80,78,71,13,10,26,10};
    copy_bytes(png,signature,8);
    be32(png+8,13);
    copy_bytes(png+12,(const Byte*)"IHDR",4);
    be32(png+16,(DWORD)w);
    be32(png+20,(DWORD)h);
    png[24]=8;
    png[25]=2;
    png[26]=png[27]=png[28]=0;
    chunk_crc(png+12,17,table);

    DWORD compressed=encode_fixed(rgb,pitch,h,png+41,idatSize);
    if(compressed) idatSize=compressed;
    else encode_stored(rgb,row,raw,png+41);
    be32(png+33,idatSize);
    copy_bytes(png+37,(const Byte*)"IDAT",4);
    chunk_crc(png+37,4+idatSize,table);
    Byte* out=png+45+idatSize;
    be32(out,0);
    copy_bytes(out+4,(const Byte*)"IEND",4);
    chunk_crc(out+4,4,table);
    *written=57+idatSize;
    return png;
}

static void capture_frame(HWND window)
{
    int w=GetSystemMetrics(0),h=GetSystemMetrics(1);
    unsigned long long bytes=w>0 && h>0 ? (unsigned long long)w*h*3 : 0;
    Byte* data=bytes && bytes<=PNG_LIMIT ? malloc(bytes):0;
    HDC screen=data ? GetDC(0) : 0;
    HDC memory=screen ? CreateCompatibleDC(screen) : 0;
    BitmapInfoHeader format={.size=sizeof(format),.width=w,.height=-h,.planes=1,.bits=32};
    void* bits=0;
    HBITMAP bitmap=memory ? CreateDIBSection(screen,&format,0,&bits,0,0) : 0;
    HGDIOBJ old=bitmap ? SelectObject(memory,bitmap) : 0;
    int result=bits && BitBlt(memory,0,0,w,h,screen,0,0,SRCCOPY|CAPTUREBLT);
    if(result)
    {
        const Byte* bgra=bits;
        for(DWORD i=0,j=0;i<(DWORD)bytes;i+=3,j+=4)
        {
            data[i]=bgra[j+2];
            data[i+1]=bgra[j+1];
            data[i+2]=bgra[j];
        }
    }
    if(old) SelectObject(memory,old);
    if(memory) DeleteDC(memory);
    if(bitmap) DeleteObject(bitmap);
    if(screen) ReleaseDC(0,screen);
    ShowWindow(window,1);
    if(!result)
    {
        if(data) free(data);
        SetWindowTextA(status,"Capture failed. Check the display mode and available memory.");
        return;
    }
    if(capture) free(capture);
    capture=data;
    width=w;
    height=h;
    savedPath[0]=0;
    char message[82];
    wsprintfA(message,"Captured %d x %d. Click Save PNG to keep it.",w,h);
    SetWindowTextA(status,message);
}

static void begin_capture(HWND window,UINT delay)
{
    if(pending) return;
    if(!SetTimer(window,CAPTURE_TIMER,delay,0))
    {
        SetWindowTextA(status,"Could not start the capture timer.");
        return;
    }
    pending=1;
    ShowWindow(window,0);
}

static void propose_path(char* path,char* root)
{
    DWORD drives=GetLogicalDrives();
    root[0]='C';root[1]=':';root[2]='/';root[3]=0;
    for(int i=0;i<26;++i)
    {
        if(!(drives & (1U<<i))) continue;
        char candidate[4]={(char)('A'+i),':','/',0};
        if(GetDriveTypeA(candidate)==DRIVE_REMOVABLE) {root[0]=candidate[0];break;}
    }
    SystemTime now;
    GetLocalTime(&now);
    wsprintfA(path,"%c:/Screenshot-%04d%02d%02d-%02d%02d%02d.png",root[0],
              now.year,now.month,now.day,now.hour,now.minute,now.second);
}

static int png_suffix(const char* path,DWORD size)
{
    return size>=4 && path[size-4]=='.' && (path[size-3]|32)=='p' &&
           (path[size-2]|32)=='n' && (path[size-1]|32)=='g';
}

static void save_capture(HWND window)
{
    if(!capture)
    {
        SetWindowTextA(status,"Capture the screen first.");
        return;
    }
    char path[PATH_CAP],root[4];
    propose_path(path,root);
    OPENFILENAMEA dialog={0};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=window;
    dialog.lpstrFile=path;
    dialog.nMaxFile=sizeof(path);
    dialog.lpstrInitialDir=root;
    dialog.lpstrTitle="Save screenshot as PNG";
    dialog.lpstrDefExt="png";
    if(!GetSaveFileNameA(&dialog)) return;
    DWORD n=str_length(path);
    if(!png_suffix(path,n))
    {
        if(n+4>=PATH_CAP)
        {
            SetWindowTextA(status,"Save path is too long.");
            return;
        }
        copy_bytes((Byte*)path+n,(const Byte*)".png",5);
        n+=4;
    }

    SetWindowTextA(status,"Encoding and saving PNG...");
    DWORD written=0;
    Byte* png=encode_png(capture,width,height,&written);
    if(!png)
    {
        SetWindowTextA(status,"Could not encode PNG. The image exceeds the size limit or memory is low.");
        return;
    }
    HANDLE file=CreateFileA(path,GENERIC_WRITE,0,0,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,0);
    int ok=0;
    if(file!=INVALID_HANDLE_VALUE)
    {
        DWORD saved=0;
        ok=WriteFile(file,png,written,&saved,0) && saved==written;
        if(!CloseHandle(file)) ok=0;
        if(!ok) DeleteFileA(path);
    }
    free(png);
    if(!ok)
    {
        SetWindowTextA(status,"Save failed. Choose a new filename on a writable drive.");
        return;
    }
    copy_bytes((Byte*)savedPath,(const Byte*)path,n+1);
    SetWindowTextA(status,"PNG saved. Click Open Image to view it.");
}

static LRESULT ScreenshotProc(HWND window,UINT message,WPARAM wp,LPARAM lp)
{
    switch(message)
    {
        case WM_CREATE:
        {
            static const char* labels[]={"Capture Now","Capture in 3s","Save PNG...","Open Image"};
            for(int i=0;i<4;++i)
                CreateWindowExA(0,"BUTTON",labels[i],WS_CHILD|WS_VISIBLE,12+i*124,15,115,29,
                                window,(HMENU)(long long)(CAPTURE_NOW+i),0,0);
            status=CreateWindowExA(0,"STATIC","Choose when to capture the full screen.",
                                  WS_CHILD|WS_VISIBLE,12,61,540,45,window,(HMENU)200,0,0);
            return 0;
        }
        case WM_COMMAND:
            switch((int)(wp&65535))
            {
                case CAPTURE_NOW: begin_capture(window,200); break;
                case CAPTURE_DELAY: begin_capture(window,3000); break;
                case SAVE_PNG: save_capture(window); break;
                case OPEN_IMAGE:
                    if(!savedPath[0]) SetWindowTextA(status,"Save the PNG first.");
                    else
                    {
                        if((long long)ShellExecuteA(window,"open",savedPath,0,0,1)<=32)
                            SetWindowTextA(status,"Could not open the saved screenshot.");
                    }
                    break;
            }
            return 0;
        case WM_TIMER:
            if(wp==CAPTURE_TIMER && pending)
            {
                KillTimer(window,CAPTURE_TIMER);
                pending=0;
                capture_frame(window);
            }
            return 0;
        case WM_DESTROY:
            if(pending) KillTimer(window,CAPTURE_TIMER);
            if(capture) free(capture);
            PostQuitMessage(0);
            return 0;
        default: return DefWindowProcA(window,message,wp,lp);
    }
}

void WinMainCRTStartup(void)
{
    WNDCLASSA wc={0};
    wc.lpfnWndProc=ScreenshotProc;
    wc.hbrBackground=CreateSolidBrush(RGB_W32(225,234,245));
    wc.lpszClassName="JGScreenshot";
    RegisterClassA(&wc);
    HWND window=CreateWindowExA(0,wc.lpszClassName,"Screenshot",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
                                CW_USEDEFAULT,CW_USEDEFAULT,570,145,0,0,0,0);
    if(!window) ExitProcess(1);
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
