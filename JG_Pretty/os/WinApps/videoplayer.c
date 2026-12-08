
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "VideoCodecs/minimp4.h"
#define STBI_NO_STDIO
#include "VideoCodecs/stb_image.h"
#include "VideoCodecs/h264bsd/h264bsd_decoder.h"
#include "VideoCodecs/helix/aacdec.h"

#define IMPORT __declspec(dllimport)
#define TAG(a,b,c,d) ((uint32_t)(a) | ((uint32_t)(b)<<8) | ((uint32_t)(c)<<16) | ((uint32_t)(d)<<24))
#define CANVAS_W 640
#define CANVAS_H 384
#define MAX_PACKET (8U * 1024U * 1024U)
#define MAX_SAMPLES 150000U

typedef void *Handle;
typedef intptr_t (*WindowProc)(Handle, unsigned, uintptr_t, intptr_t);
typedef struct {
    unsigned style;
    WindowProc proc;
    int classExtra, windowExtra;
    Handle instance, icon, cursor, background;
    const char *menu, *name;
} WindowClass;
typedef struct { Handle hwnd; unsigned msg; uintptr_t w; intptr_t l; unsigned time; int x,y; } Message;
typedef struct { unsigned caps; } Caps;
typedef struct { unsigned size, flags, fourcc, bits, r,g,b,a; } PixelFormat;
typedef struct {
    unsigned size, flags, height, width;
    int pitch;
    unsigned count, mipmaps, alpha, reserved;
    void *pixels;
    unsigned colorKeys[8];
    PixelFormat format;
    Caps caps;
} SurfaceDesc;
typedef struct { void **v; } ComObject;
typedef struct {
    unsigned short tag, channels;
    unsigned rate, avgBytes;
    unsigned short align, bits, extra;
} WaveFormat;
typedef struct {
    char *data;
    unsigned length, written;
    uintptr_t user;
    unsigned flags, loops;
    void *next;
    uintptr_t reserved;
} WaveHeader;

IMPORT Handle GetModuleHandleA(const char *);
IMPORT char *GetCommandLineA(void);
IMPORT void Sleep(unsigned);
IMPORT uint64_t GetTickCount64(void);
IMPORT void ExitProcess(unsigned);
IMPORT Handle CreateFileA(const char *, unsigned, unsigned, void *, unsigned, unsigned, Handle);
IMPORT unsigned GetFileSize(Handle, unsigned *);
IMPORT unsigned SetFilePointer(Handle, int, int *, unsigned);
IMPORT int ReadFile(Handle, void *, unsigned, unsigned *, void *);
IMPORT int CloseHandle(Handle);
IMPORT unsigned short RegisterClassA(const WindowClass *);
IMPORT Handle CreateWindowExA(unsigned, const char *, const char *, unsigned, int, int, int, int, Handle, Handle, Handle, void *);
IMPORT int DestroyWindow(Handle);
IMPORT int ShowWindow(Handle,int);
IMPORT int SetWindowTextA(Handle, const char *);
IMPORT int PeekMessageA(Message *, Handle, unsigned, unsigned, unsigned);
IMPORT intptr_t DispatchMessageA(const Message *);
IMPORT intptr_t DefWindowProcA(Handle, unsigned, uintptr_t, intptr_t);
typedef struct {
    unsigned size;
    Handle owner, instance;
    const char *filter;
    char *customFilter;
    unsigned maxCustom, filterIndex;
    char *file;
    unsigned maxFile;
    char *fileTitle;
    unsigned maxTitle;
    const char *initialDir, *title;
    unsigned flags;
    unsigned short fileOffset, extension;
    const char *defaultExtension;
    intptr_t user;
    void *hook;
    const char *templateName;
} OpenFileName;
IMPORT int GetOpenFileNameA(OpenFileName *);
IMPORT int MessageBoxA(Handle, const char *, const char *, unsigned);
IMPORT int DirectDrawCreate(void *, ComObject **, void *);
IMPORT unsigned waveOutOpen(Handle *, unsigned, const WaveFormat *, uintptr_t, uintptr_t, unsigned);
IMPORT unsigned waveOutPrepareHeader(Handle, WaveHeader *, unsigned);
IMPORT unsigned waveOutWrite(Handle, WaveHeader *, unsigned);
IMPORT unsigned waveOutUnprepareHeader(Handle, WaveHeader *, unsigned);
IMPORT unsigned waveOutReset(Handle);
IMPORT unsigned waveOutClose(Handle);

typedef struct { uint32_t offset, size, time; } Sample;
typedef struct { Sample *items; unsigned count, capacity; } SampleList;

typedef struct {
    Handle file, audio;
    unsigned size;
    int mp4, videoTrack, audioTrack;
    MP4D_demux_t demux;
    SampleList aviVideo, aviAudio;
    int aviVideoStream, aviAudioStream;
    unsigned aviScale, aviRate, aviAudioBytes;
    WaveFormat wave;
    storage_t *h264;
    HAACDecoder aac;
    unsigned char *packet;
    unsigned packetSize, vIndex, aIndex, duration;
    unsigned cacheOffset, cacheLength;
    unsigned char mp4Cache[16384];
    uint64_t started, position;
    int paused, quit, seek;
    const char *status;
    Handle window;
    ComObject *ddraw, *front, *back;
    short pcm[2048];
} Player;
static Player *player;

static unsigned le16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned le32(const unsigned char *p) { return le16(p) | le16(p+2) << 16; }

static int read_at(Player *p, uint64_t offset, void *buf, unsigned size)
{
    unsigned read = 0;
    return offset <= p->size && size <= p->size - offset &&
        SetFilePointer(p->file, (int)offset, NULL, 0) == offset &&
        ReadFile(p->file, buf, size, &read, NULL) && read == size;
}

static int mp4_read(int64_t offset, void *buf, size_t size, void *token)
{
    Player *p=token;
    if (offset<0 || (uint64_t)offset>p->size || size>p->size-(uint64_t)offset) return 1;
    unsigned pos=(unsigned)offset;
    unsigned char *out=buf;
    while (size)
    {
        if (pos<p->cacheOffset || pos-p->cacheOffset>=p->cacheLength)
        {
            unsigned start=pos & ~(unsigned)(sizeof(p->mp4Cache)-1);
            unsigned length=p->size-start;
            if (length>sizeof(p->mp4Cache)) length=sizeof(p->mp4Cache);
            if (!read_at(p,start,p->mp4Cache,length)) return 1;
            p->cacheOffset=start;
            p->cacheLength=length;
        }
        unsigned inside=pos-p->cacheOffset;
        unsigned take=p->cacheLength-inside;
        if (take>size) take=(unsigned)size;
        memcpy(out,p->mp4Cache+inside,take);
        out+=take; pos+=take; size-=take;
    }
    return 0;
}

static int append(SampleList *list, Sample sample)
{
    if (list->count >= MAX_SAMPLES) return 0;
    if (list->count == list->capacity)
    {
        unsigned capacity = list->capacity ? list->capacity * 2 : 128;
        Sample *items = realloc(list->items, capacity * sizeof(*items));
        if (!items) return 0;
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = sample;
    return 1;
}

static int avi_stream(Player *p, unsigned begin, unsigned end, int index)
{
    unsigned char header[56], format[40], chunk[8];
    int gotHeader = 0, gotFormat = 0;
    memset(format, 0, sizeof(format));
    while (end - begin >= 8)
    {
        if (!read_at(p, begin, chunk, 8)) return 0;
        unsigned size = le32(chunk+4), start = begin+8, id = le32(chunk);
        if (size > end-start) return 0;
        if (id == TAG('s','t','r','h') && size >= sizeof(header))
            gotHeader = read_at(p, start, header, sizeof(header));
        if (id == TAG('s','t','r','f') && size >= 16)
            gotFormat = read_at(p, start, format, size < sizeof(format) ? size : sizeof(format));
        if (size + (size & 1U) > end-start) break;
        begin = start + size + (size & 1U);
    }
    if (!gotHeader || !gotFormat) return 1;
    unsigned type = le32(header);
    if (type == TAG('v','i','d','s') && p->aviVideoStream < 0 &&
        (le32(header+4) == TAG('M','J','P','G') || le32(format+16) == TAG('M','J','P','G')))
    {
        p->aviScale = le32(header+20);
        p->aviRate = le32(header+24);
        if (p->aviScale && p->aviRate && p->aviScale <= p->aviRate) p->aviVideoStream = index;
    }
    if (type == TAG('a','u','d','s') && p->aviAudioStream < 0 && le16(format) == 1)
    {
        unsigned channels=le16(format+2), rate=le32(format+4), align=le16(format+12), bits=le16(format+14);
        if ((channels == 1 || channels == 2) && (bits == 8 || bits == 16) &&
            rate >= 8000 && rate <= 48000 && align == channels * bits / 8)
        {
            p->aviAudioStream = index;
            p->wave = (WaveFormat){1, channels, rate, rate*align, align, bits, 0};
        }
    }
    return 1;
}

static int avi_chunks(Player *p, unsigned begin, unsigned end, int mode, int depth, int *streams)
{
    if (depth > 8) return 0;
    unsigned char chunk[12];
    while (end - begin >= 8)
    {
        if (!read_at(p, begin, chunk, 8)) return 0;
        unsigned id = le32(chunk), size = le32(chunk+4), data = begin+8;
        if (size > end-data || size + (size & 1U) > end-data) return 0;
        if (id == TAG('L','I','S','T') && size >= 4)
        {
            if (!read_at(p,data,chunk+8,4)) return 0;
            unsigned kind=le32(chunk+8);
            if (kind == TAG('h','d','r','l') && mode == 0)
            {
                if (!avi_chunks(p,data+4,data+size,1,depth+1,streams)) return 0;
            }
            else if (kind == TAG('s','t','r','l') && mode == 1)
            {
                if (!avi_stream(p,data+4,data+size,(*streams)++)) return 0;
            }
            else if ((kind == TAG('m','o','v','i') && mode == 0) ||
                     (kind == TAG('r','e','c',' ') && mode == 2))
            {
                if (!avi_chunks(p,data+4,data+size,2,depth+1,streams)) return 0;
            }
        }
        else if (mode == 2 && size && chunk[0] >= '0' && chunk[0] <= '9' &&
                 chunk[1] >= '0' && chunk[1] <= '9')
        {
            int index = (chunk[0]-'0')*10+chunk[1]-'0';
            if (index == p->aviVideoStream && chunk[2] == 'd' && (chunk[3] == 'c' || chunk[3] == 'b'))
            {
                unsigned ts = (unsigned)((uint64_t)p->aviVideo.count * p->aviScale * 1000 / p->aviRate);
                if (!append(&p->aviVideo,(Sample){data,size,ts})) return 0;
            }
            else if (index == p->aviAudioStream && chunk[2] == 'w' && chunk[3] == 'b')
            {
                unsigned ts = (unsigned)((uint64_t)p->aviAudioBytes * 1000 / p->wave.avgBytes);
                if (!append(&p->aviAudio,(Sample){data,size,ts})) return 0;
                p->aviAudioBytes += size;
            }
        }
        begin = data + size + (size & 1U);
    }
    return 1;
}

static unsigned count_samples(Player *p, int audio)
{
    if (!p->mp4) return audio ? p->aviAudio.count : p->aviVideo.count;
    int index=audio ? p->audioTrack : p->videoTrack;
    return index >= 0 ? p->demux.track[index].sample_count : 0;
}

static Sample sample_at(Player *p, int audio, unsigned index, int *sync)
{
    if (!p->mp4)
    {
        if (sync) *sync = 1;
        return (audio ? p->aviAudio.items : p->aviVideo.items)[index];
    }
    unsigned track = audio ? p->audioTrack : p->videoTrack;
    unsigned size=0, dts=0, pts=0, duration=0;
    uint64_t offset=MP4D_frame_offset(&p->demux,track,index,&size,&dts,&pts,&duration,sync);
    if (offset > p->size || size > p->size-offset) return (Sample){0};
    return (Sample){(unsigned)offset,size,(unsigned)((uint64_t)dts*1000/p->demux.track[track].timescale)};
}

static int packet(Player *p, Sample sample)
{
    if (!sample.size || sample.size > MAX_PACKET) return 0;
    if (sample.size + 4 > p->packetSize)
    {
        unsigned char *next = realloc(p->packet,sample.size+4);
        if (!next) return 0;
        p->packet=next;
        p->packetSize=sample.size+4;
    }
    return read_at(p,sample.offset,p->packet+4,sample.size);
}

static void set_status(Player *p, const char *status)
{
    p->status=status;
    if (p->window) SetWindowTextA(p->window,status);
}

static intptr_t window_proc(Handle window, unsigned msg, uintptr_t key, intptr_t param)
{
    if (msg == 0x0010 || (msg == 0x0100 && key == 27))
    {
        player->quit=1;
        return 0;
    }
    if (msg == 0x0100)
    {
        if (key == 32) player->paused = !player->paused;
        else if (key == 0x25) player->seek = -5;
        else if (key == 0x27) player->seek = 5;
        else if (key == 'R') player->seek = -2147483647;
        return 0;
    }
    if (msg == 0x0201)
    {
        player->paused=!player->paused;
        return 0;
    }
    return DefWindowProcA(window,msg,key,param);
}

static void release(ComObject *obj)
{
    if (obj) ((unsigned (*)(ComObject *))obj->v[2])(obj);
}

static int setup_window(Player *p)
{
    Handle instance = GetModuleHandleA(NULL);
    WindowClass wc={.proc=window_proc,.instance=instance,.name="JGVideoPlayer"};
    RegisterClassA(&wc);
    p->window=CreateWindowExA(0,wc.name,"Video Player",0x10cf0000,110,70,CANVAS_W+4,CANVAS_H+26,NULL,NULL,instance,NULL);
    p->status="Cannot create a playback window or DirectDraw object.";
    if (!p->window || DirectDrawCreate(NULL,&p->ddraw,NULL) || !p->ddraw) return 0;
    p->status="Cannot configure DirectDraw playback surfaces.";
    ComObject *dd=p->ddraw;
    if (((int (*)(ComObject *,Handle,unsigned))dd->v[20])(dd,p->window,8) ||
        ((int (*)(ComObject *,unsigned,unsigned,unsigned))dd->v[21])(dd,CANVAS_W,CANVAS_H,32)) return 0;
    SurfaceDesc desc={.size=sizeof(desc),.flags=0x21,.count=1,.caps={0x218}};
    if (((int (*)(ComObject *,SurfaceDesc *,ComObject **,void *))dd->v[6])(dd,&desc,&p->front,NULL) || !p->front)
        return 0;
    Caps caps={4};
    if (((int (*)(ComObject *,Caps *,ComObject **))p->front->v[12])(p->front,&caps,&p->back) || !p->back) return 0;
    ShowWindow(p->window,1);
    return 1;
}

static void draw_frame(Player *p, const unsigned char *pixels, unsigned w, unsigned h,
                       unsigned stride, int bgra)
{
    if (!w || !h || w > 1920 || h > 1920) return;
    unsigned dw=CANVAS_W, dh=h*dw/w;
    if (dh > CANVAS_H) { dh=CANVAS_H; dw=w*dh/h; }
    if (!dw || !dh) return;
    unsigned left=(CANVAS_W-dw)/2, top=(CANVAS_H-dh)/2;
    SurfaceDesc dest={.size=sizeof(dest)};
    ComObject *back=p->back;
    if (((int (*)(ComObject *,void *,SurfaceDesc *,unsigned,Handle))back->v[25])(back,NULL,&dest,0,NULL) ||
        !dest.pixels) return;
    for (unsigned y=0;y<CANVAS_H;y++)
    {
        uint32_t *row=(uint32_t *)((unsigned char *)dest.pixels+y*dest.pitch);
        memset(row,0,CANVAS_W*4);
        if (y < top || y>=top+dh) continue;
        const unsigned char *src=pixels+(y-top)*h/dh*stride;
        for (unsigned x=0;x<dw;x++)
        {
            const unsigned char *px=src+(x*w/dw)*(bgra ? 4 : 3);
            row[left+x]=bgra ? ((unsigned)px[2]<<16)|((unsigned)px[1]<<8)|px[0] :
                              ((unsigned)px[0]<<16)|((unsigned)px[1]<<8)|px[2];
        }
    }
    ((int (*)(ComObject *,void *))back->v[32])(back,NULL);
    ((int (*)(ComObject *,ComObject *,unsigned))p->front->v[11])(p->front,NULL,0);
}

static int h264_nal(Player *p, unsigned char *nal, unsigned size, unsigned id, int display)
{
    unsigned pos=0, retries=0;
    while (pos<size)
    {
        u32 consumed=0;
        u32 result=h264bsdDecode(p->h264,nal+pos,size-pos,id,&consumed);
        if (result >= H264BSD_ERROR || consumed > size-pos) return 0;
        if (result == H264BSD_HDRS_RDY && (h264bsdPicWidth(p->h264)>120 || h264bsdPicHeight(p->h264)>120)) return 0;
        if (result == H264BSD_PIC_RDY)
        {
            u32 frameId, key, errors;
            u32 *pixels;
            while ((pixels=h264bsdNextOutputPictureBGRA(p->h264,&frameId,&key,&errors)))
            {
                u32 crop,left,width,top,height;
                unsigned stride=h264bsdPicWidth(p->h264)*16;
                h264bsdCroppingParams(p->h264,&crop,&left,&width,&top,&height);
                if (!crop) { left=top=0; width=stride; height=h264bsdPicHeight(p->h264)*16; }
                if (display) draw_frame(p,(unsigned char *)(pixels+top*stride+left),width,height,stride*4,1);
            }
        }
        if (!consumed && ++retries > 3) return 0;
        if (consumed) retries=0;
        pos+=consumed;
    }
    return 1;
}

static int start_h264(Player *p)
{
    if (p->h264) { h264bsdShutdown(p->h264); h264bsdFree(p->h264); }
    p->h264=h264bsdAlloc();
    if (!p->h264) return 0;
    if (h264bsdInit(p->h264,1)!=H264BSD_RDY)
    {
        h264bsdFree(p->h264);
        p->h264=NULL;
        return 0;
    }
    for (int type=0;type<2;type++)
    {
        int loaded=0;
        for (int i=0;;i++)
        {
            int size=0;
            const void *param=type ? MP4D_read_pps(&p->demux,p->videoTrack,i,&size) :
                                     MP4D_read_sps(&p->demux,p->videoTrack,i,&size);
            if (!param) break;
            if (size <= 0 || size > 4092) return 0;
            if (!type && (size < 2 || ((const unsigned char *)param)[1] != 66))
            {
                p->status="This H.264 profile is unsupported. Encode with the Baseline profile.";
                return 0;
            }
            unsigned char *nal=malloc(size+4);
            if (!nal) return 0;
            memcpy(nal,"\0\0\0\1",4);
            memcpy(nal+4,param,size);
            int ok=h264_nal(p,nal,size+4,0,0);
            free(nal);
            if (!ok) { p->status="H.264 decoder rejected the stream parameters."; return 0; }
            loaded=1;
        }
        if (!loaded) return 0;
    }
    return 1;
}

static int show_sample(Player *p, Sample sample, int display)
{
    if (!packet(p,sample)) return 0;
    unsigned char *data=p->packet+4;
    if (!p->mp4)
    {
        if (!display) return 1;
        int w,h,ch;
        unsigned char *rgb=stbi_load_from_memory(data,(int)sample.size,&w,&h,&ch,3);
        if (!rgb) return 0;
        draw_frame(p,rgb,(unsigned)w,(unsigned)h,(unsigned)w*3,0);
        stbi_image_free(rgb);
        return 1;
    }
    unsigned prefix=p->demux.track[p->videoTrack].CodecDescription.avc1.lengthSizeMinusOne+1;
    if (prefix > 4) return 0;
    unsigned pos=0;
    while (pos<sample.size)
    {
        if (prefix>sample.size-pos) return 0;
        unsigned amount=0;
        for (unsigned i=0;i<prefix;i++) amount=(amount<<8)|data[pos+i];
        pos+=prefix;
        if (!amount || amount>sample.size-pos) return 0;
        memcpy(data+pos-4,"\0\0\0\1",4);
        if (!h264_nal(p,data+pos-4,amount+4,p->vIndex,display)) return 0;
        pos+=amount;
    }
    return 1;
}

static int configure_audio(Player *p)
{
    if (p->mp4)
    {
        static const unsigned rates[]={96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350};
        if (p->audioTrack < 0) return 0;
        MP4D_track_t *track=&p->demux.track[p->audioTrack];
        if (!track->dsi || track->dsi_bytes<2) return 0;
        unsigned profile=track->dsi[0]>>3, rate=((track->dsi[0]&7)<<1)|(track->dsi[1]>>7);
        unsigned chans=(track->dsi[1]>>3)&15;
        if (profile!=2 || rate>=sizeof(rates)/sizeof(rates[0]) || rates[rate]>48000 ||
            (chans!=1 && chans!=2) || (track->dsi[1]&7)) return 0;
        p->aac=AACInitDecoder();
        if (!p->aac) return 0;
        AACFrameInfo info={.nChans=(int)chans,.sampRateCore=(int)rates[rate],.profile=1};
        if (AACSetRawBlockParams(p->aac,0,&info)) return 0;
        p->wave=(WaveFormat){1,chans,rates[rate],rates[rate]*chans*2,chans*2,16,0};
    }
    if (!p->wave.rate) return 0;
    return waveOutOpen(&p->audio,0xffffffff,&p->wave,0,0,0)==0;
}

static int play_audio(Player *p, Sample sample)
{
    if (!packet(p,sample)) return 0;
    unsigned char *data=p->packet+4;
    unsigned size=sample.size;
    if (p->mp4)
    {
        int left=(int)size;
        if (AACDecode(p->aac,&data,&left,p->pcm)) return 0;
        AACFrameInfo info;
        AACGetLastFrameInfo(p->aac,&info);
        if (info.outputSamps<=0 || info.outputSamps>2048 || info.nChans!=p->wave.channels ||
            info.sampRateOut!=(int)p->wave.rate) return 0;
        data=(unsigned char *)p->pcm;
        size=(unsigned)info.outputSamps*2;
    }
    if (!p->wave.align || size%p->wave.align) return 0;
    WaveHeader header={.data=(char *)data,.length=size};
    if (waveOutPrepareHeader(p->audio,&header,sizeof(header))) return 0;
    unsigned result=waveOutWrite(p->audio,&header,sizeof(header));
    while (!result && !(header.flags&1)) Sleep(1);
    waveOutUnprepareHeader(p->audio,&header,sizeof(header));
    return result==0;
}

static int open_movie(Player *p, const char *path)
{
    p->videoTrack=p->audioTrack=p->aviVideoStream=p->aviAudioStream=-1;
    p->status="Cannot read this file. Check the path and the 32 MiB size limit.";
    p->file=CreateFileA(path,0x80000000U,1,NULL,3,0x08000000U,NULL);
    if (p->file==(Handle)(intptr_t)-1) return 0;
    p->size=GetFileSize(p->file,NULL);
    unsigned char head[12];
    if (p->size>32U*1024U*1024U || !read_at(p,0,head,12)) return 0;
    p->status="Unsupported or damaged file. Use MJPEG/PCM AVI or H.264 Baseline/AAC-LC MP4.";
    if (le32(head)==TAG('R','I','F','F') && le32(head+8)==TAG('A','V','I',' '))
    {
        unsigned size=le32(head+4);
        int streams=0;
        if (size<4 || size>p->size-8 || !avi_chunks(p,12,size+8,0,0,&streams) || !p->aviVideo.count)
            return 0;
        p->duration=(unsigned)((uint64_t)p->aviVideo.count*p->aviScale*1000/p->aviRate);
    }
    else
    {
        p->mp4=1;
        p->status="Cannot parse the MP4 container.";
        if (!MP4D_open(&p->demux,mp4_read,p,p->size)) return 0;
        for (unsigned i=0;i<p->demux.track_count;i++)
        {
            MP4D_track_t *track=&p->demux.track[i];
            if (!track->timescale || !track->sample_count || track->sample_count>MAX_SAMPLES) continue;
            if (track->handler_type==MP4D_HANDLER_TYPE_VIDE &&
                track->object_type_indication==MP4_OBJECT_TYPE_AVC && p->videoTrack<0 &&
                track->SampleDescription.video.width<=1920 && track->SampleDescription.video.height<=1920)
                p->videoTrack=(int)i;
            if (track->handler_type==MP4D_HANDLER_TYPE_SOUN &&
                track->object_type_indication==0x40 && p->audioTrack<0)
                p->audioTrack=(int)i;
        }
        p->status="MP4 contains no supported AVC video track.";
        if (p->videoTrack<0) return 0;
        p->status="Cannot initialize H.264. Use Baseline profile at up to 1920 pixels per side.";
        if (!start_h264(p)) return 0;
        MP4D_track_t *track=&p->demux.track[p->videoTrack];
        uint64_t units=((uint64_t)track->duration_hi<<32)|track->duration_lo;
        p->duration=units <= UINT64_MAX/1000 ? (unsigned)(units*1000/track->timescale) : 0;
        if (!p->duration) p->duration=sample_at(p,0,track->sample_count-1,NULL).time+40;
    }
    if (!p->duration) p->status="The video duration is zero or invalid.";
    return p->duration>0;
}

static unsigned lower_bound(Player *p, int audio, unsigned ms)
{
    unsigned lo=0,hi=count_samples(p,audio);
    while (lo<hi)
    {
        unsigned mid=lo+(hi-lo)/2;
        if (sample_at(p,audio,mid,NULL).time<ms) lo=mid+1;
        else hi=mid;
    }
    return lo;
}

static int seek_to(Player *p, unsigned ms)
{
    p->vIndex=lower_bound(p,0,ms);
    if (p->vIndex>=count_samples(p,0)) p->vIndex=count_samples(p,0)-1;
    if (p->mp4)
    {
        int key=0;
        while (p->vIndex && !key)
        {
            sample_at(p,0,p->vIndex,&key);
            if (!key) p->vIndex--;
        }
        if (!start_h264(p)) return 0;
        if (p->aac) AACFlushCodec(p->aac);
    }
    p->aIndex=lower_bound(p,1,ms);
    if (p->audio) waveOutReset(p->audio);
    p->position=ms;
    p->started=GetTickCount64()-ms;
    return 1;
}

static void run(Player *p)
{
    int hasAudio=configure_audio(p), wasPaused=0, eof=0;
    const char *title=hasAudio ? "Video Player | Space: pause  Arrows: seek  R: restart" :
                                "Video Player | Silent  Space: pause  Arrows: seek  R: restart";
    set_status(p,title);
    p->started=GetTickCount64();
    while (!p->quit)
    {
        Message event;
        while (PeekMessageA(&event,NULL,0,0,1))
        {
            if (event.msg==0x0012) p->quit=1;
            else DispatchMessageA(&event);
        }
        if (p->quit) break;
        if (p->seek)
        {
            int64_t target=(int64_t)p->position+(int64_t)p->seek*1000;
            unsigned cue=target<0 ? 0 : target>=p->duration ? p->duration-1 : (unsigned)target;
            if (!seek_to(p,cue)) { set_status(p,"Video Player | Seek failed"); break; }
            p->seek=0; eof=0; p->paused=0;
            set_status(p,title);
        }
        if (wasPaused!=p->paused)
        {
            if (!p->paused) p->started=GetTickCount64()-p->position;
            else if (p->audio) waveOutReset(p->audio);
            set_status(p,p->paused ? "Video Player | Paused  Space: resume" : title);
            wasPaused=p->paused;
        }
        if (p->paused || eof) { Sleep(8); continue; }
        p->position=GetTickCount64()-p->started;
        unsigned videoCount=count_samples(p,0), audioCount=hasAudio ? count_samples(p,1) : 0;
        if (p->vIndex<videoCount)
        {
            Sample sample=sample_at(p,0,p->vIndex,NULL);
            if (sample.time<=p->position)
            {
                int display=p->vIndex+1==videoCount || sample_at(p,0,p->vIndex+1,NULL).time>p->position;
                if (!show_sample(p,sample,display))
                {
                    MessageBoxA(p->window,"Cannot decode this video frame. MP4 requires H.264 Baseline.","Video Player",0);
                    break;
                }
                p->vIndex++;
            }
        }
        if (p->aIndex<audioCount)
        {
            Sample sample=sample_at(p,1,p->aIndex,NULL);
            if (sample.time<=p->position+15)
            {
                if (!play_audio(p,sample)) { hasAudio=0; set_status(p,"Video Player | Audio decoding stopped"); }
                p->aIndex++;
            }
        }
        if (p->vIndex>=videoCount && p->aIndex>=audioCount && p->position>=p->duration)
        {
            eof=1;
            set_status(p,"Video Player | Finished  R: replay");
        }
        Sleep(1);
    }
}

static const char *media_path(void)
{
    const char *arg=GetCommandLineA();
    if (!arg) return NULL;
    if (*arg=='"') { arg++; while (*arg && *arg!='"') arg++; if (*arg) arg++; }
    else { while (*arg && *arg!=' ') arg++; }
    while (*arg==' ') arg++;
    return *arg ? arg : NULL;
}

void WinMainCRTStartup(void)
{
    const char *arg=media_path();
    char path[256]={0};
    if (!arg)
    {
        OpenFileName dialog={.size=sizeof(dialog),.file=path,.maxFile=sizeof(path),
                             .title="Open AVI or MP4"};
        if (!GetOpenFileNameA(&dialog)) { ExitProcess(0); return; }
    }
    else
    {
        int quoted=*arg=='"';
        if (quoted) arg++;
        size_t length=0;
        while (arg[length] && (!quoted || arg[length]!='"')) length++;
        if (!length || length>=sizeof(path)) { ExitProcess(1); return; }
        memcpy(path,arg,length);
        path[length]=0;
    }
    Player *p=calloc(1,sizeof(*p));
    if (!p) { ExitProcess(1); return; }
    player=p;
    int ok=open_movie(p,path) && setup_window(p);
    if (ok) run(p);
    else MessageBoxA(p->window,p->status,"Video Player",0);
    if (p->audio) { waveOutReset(p->audio); waveOutClose(p->audio); }
    if (p->aac) AACFreeDecoder(p->aac);
    if (p->h264) { h264bsdShutdown(p->h264); h264bsdFree(p->h264); }
    if (p->mp4) MP4D_close(&p->demux);
    if (p->file && p->file!=(Handle)(intptr_t)-1) CloseHandle(p->file);
    release(p->back); release(p->front); release(p->ddraw);
    if (p->window) DestroyWindow(p->window);
    free(p->packet); free(p->aviVideo.items); free(p->aviAudio.items);
    free(p);
    ExitProcess(ok ? 0 : 1);
}
