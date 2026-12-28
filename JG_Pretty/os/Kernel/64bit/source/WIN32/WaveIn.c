/**
 *  파일 : WIN32/WaveIn.c
 *
 *  전체 기능 : winmm의 소리 입력(waveIn). USB 마이크의 소리를 프로그램이 정한 형식으로 바꾸어 버퍼에 채운다
 *    프로그램 안에 스레드를 하나 만들어, 버퍼가 차면 프로그램이 고른 방법(함수, 이벤트, 창 메시지)으로 알린다.
 *    프로그램 하나가 동시에 하나만 열 수 있다. 32비트 프로그램(WoW64)에는 아직 이어지지 않았다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32DirectX.c(이름 표), WIN32/PELoader.c
 */
#include "WaveIn.h"
#include "Win32API.h"
#include "../USB/usb_mic.h"
#include "../USB/usb_mic_format.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Synchronization.h"
#include "../Task.h"
#include "../DebugLog.h"

#define H_WAVEIN            ((W32_HANDLE)0x9200ULL)

#define MMERR_BADDEVICE     2
#define MMERR_ALLOCATED     4
#define MMERR_INVALHANDLE   5
#define MMERR_NODRIVER      6
#define MMERR_NOMEM         7
#define MMERR_INVALPARAM    11
#define WAVERR_BADFORMAT    32
#define WAVERR_STILLPLAYING 33
#define WAVERR_UNPREPARED   34

#define WHDR_DONE           1
#define WHDR_PREPARED       2
#define WHDR_INQUEUE        16

#define MM_WIM_OPEN         0x3BE
#define MM_WIM_CLOSE        0x3BF
#define MM_WIM_DATA         0x3C0

#define WAVE_FORMAT_QUERY   1
#define CALLBACK_TYPEMASK   0x00070000U
#define CALLBACK_WINDOW     0x00010000U
#define CALLBACK_FUNCTION   0x00030000U
#define CALLBACK_EVENT      0x00050000U

#define WAVEIN_FRAMES       2048

typedef void (WIN32_ABI *WAVEIN_PROC)(W32_HANDLE hwi, DWORD msg, QWORD inst, QWORD p1, QWORD p2);

typedef struct
{
    MUTEX         lock;                 // of the list and of running
    int           listener;             // see usb_mic.c
    WORD          channels, bits;
    DWORD         rate;
    QWORD         callback, inst;
    DWORD         flags;
    W32_WAVEHDR  *head, *tail;          // waiting buffers, the first one is being filled
    volatile BOOL running, closing, ended;
    QWORD         bytes;                // since the start
    MIC_RESAMPLER resampler;
    int           inCount;              // frames in 'in' that are not used yet
    short         in[WAVEIN_FRAMES * 2];
    short         out[WAVEIN_FRAMES * 2];
} WAVEIN;

/**
 *  프로그램이 연 소리 입력 찾기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *  반환   : WAVEIN* - 상태, 열지 않았으면 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInAddBuffer() → wavein_get()
 *  호출하는 곳 : w32_waveInOpen(), w32_waveInAddBuffer(), w32_waveInStart(), w32_waveInStop(), w32_waveInReset(), w32_waveInClose() 외 2곳
 *  호출하는 함수 : Win32_GetCurrentProcess()
 */
static WAVEIN* wavein_get(W32_HANDLE hwi)
{
    WIN32_PROCESS* process = Win32_GetCurrentProcess();
    return process && hwi == H_WAVEIN ? (WAVEIN*)process->waveIn : 0;
}

/**
 *  프로그램에 알리기
 *
 *  입력   : w (WAVEIN*) - 소리 입력
 *           msg (DWORD) - MM_WIM_...
 *           pwh (W32_WAVEHDR*) - 다 찬 버퍼 (MM_WIM_DATA일 때)
 *  반환   : 없음
 *  콜스택 : Win32 앱의 스레드 wavein_thread() → wavein_tell()
 *  호출하는 곳 : wavein_thread(), wavein_give_back(), w32_waveInOpen(), w32_waveInClose()
 *  호출하는 함수 : Win32_ResolveImport(), (콜백) 프로그램의 함수
 */
static void wavein_tell(WAVEIN* w, DWORD msg, W32_WAVEHDR* pwh)
{
    // [비트] 비트 18~16 = 알리는 방법
    switch (w->flags & CALLBACK_TYPEMASK)
    {
    case CALLBACK_FUNCTION:
        if (w->callback) ((WAVEIN_PROC)w->callback)(H_WAVEIN, msg, w->inst, (QWORD)pwh, 0);
        break;
    case CALLBACK_EVENT:
    {
        W32_BOOL (WIN32_ABI *setEvent)(W32_HANDLE) = Win32_ResolveImport("kernel32.dll", "SetEvent");
        if (setEvent) setEvent((W32_HANDLE)w->callback);
        break;
    }
    case CALLBACK_WINDOW:
    {
        W32_BOOL (WIN32_ABI *post)(W32_HWND, W32_UINT, W32_WPARAM, W32_LPARAM) = Win32_ResolveImport("user32.dll", "PostMessageA");
        if (post) post((W32_HWND)w->callback, msg, (W32_WPARAM)H_WAVEIN, (W32_LPARAM)pwh);
        break;
    }
    }
}

/**
 *  맨 앞의 버퍼를 줄에서 떼고 다 됐다고 표시하기 (lock을 쥐고 부른다)
 *
 *  입력   : w (WAVEIN*) - 소리 입력
 *  반환   : W32_WAVEHDR* - 뗀 버퍼, 없으면 0
 *  콜스택 : Win32 앱의 스레드 wavein_thread() → wavein_pop()
 *  호출하는 곳 : wavein_thread(), wavein_give_back()
 */
static W32_WAVEHDR* wavein_pop(WAVEIN* w)
{
    W32_WAVEHDR* h = w->head;
    if (!h) return 0;
    w->head = (W32_WAVEHDR*)h->lpNext;
    if (!w->head) w->tail = 0;
    h->lpNext = 0;
    // [비트] 줄에 있다는 표시를 끄고 다 됐다는 표시를 켠다
    h->dwFlags = (h->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
    return h;
}

/**
 *  버퍼를 채우는 스레드의 본문. 기다리는 버퍼가 없으면 소리는 usb_mic.c의 고리 버퍼에 남아 있는다
 *
 *  입력   : param (void*) - 소리 입력(WAVEIN)
 *  반환   : DWORD - 0
 *  콜스택 : Win32 앱의 스레드 wavein_thread()
 *  호출하는 곳 : w32_waveInOpen()(스레드로 만든다)
 *  호출하는 함수 : Lock(), USB_Mic_Read(), Mic_Resample(), Unlock(), wavein_tell(), Sleep()
 */
static DWORD WIN32_ABI wavein_thread(void* param)
{
    WAVEIN* w = (WAVEIN*)param;
    DWORD frameBytes = (DWORD)w->channels * w->bits / 8;
    while (!w->closing)
    {
        W32_WAVEHDR* full = 0;
        int made = 0;
        Lock(&w->lock);
        if (w->running && w->head)
        {
            W32_WAVEHDR* h = w->head;
            DWORD rate = 0;
            int used = 0, i, room = (int)((h->dwBufferLength - h->dwBytesRecorded) / frameBytes);
            int got = USB_Mic_Read(w->listener, w->in + w->inCount * 2, WAVEIN_FRAMES - w->inCount, &rate);
            BYTE* to = (BYTE*)h->lpData + h->dwBytesRecorded;
            w->inCount += got;
            if (room > WAVEIN_FRAMES) room = WAVEIN_FRAMES;
            if (rate && w->inCount)
                made = Mic_Resample(&w->resampler, w->in, w->inCount, rate, w->rate, w->out, room, &used);
            for (i = 0; i < made; i++)
            {
                int l = w->out[i * 2], r = w->out[i * 2 + 1], c;
                if (w->channels == 1) l = (l + r) / 2;
                for (c = 0; c < w->channels; c++)
                {
                    int v = c ? r : l;
                    // [비트] 8비트는 위 바이트만 쓰고 가운데를 128로 옮긴다
                    if (w->bits == 8) *to++ = (BYTE)((v >> 8) + 128);
                    else { *(short*)to = (short)v; to += 2; }
                }
            }
            w->inCount -= used;
            for (i = 0; i < w->inCount * 2; i++) w->in[i] = w->in[used * 2 + i];
            h->dwBytesRecorded += (DWORD)made * frameBytes;
            w->bytes += (DWORD)made * frameBytes;
            if (h->dwBufferLength - h->dwBytesRecorded < frameBytes) full = wavein_pop(w);
        }
        Unlock(&w->lock);
        if (full) wavein_tell(w, MM_WIM_DATA, full);
        else if (made < WAVEIN_FRAMES / 2) Sleep(5);
    }
    w->ended = TRUE;
    return 0;
}

/**
 *  기다리던 버퍼 돌려주기
 *
 *  입력   : w (WAVEIN*) - 소리 입력
 *           all (BOOL) - FALSE면 채우던 버퍼 하나만
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInReset() → wavein_give_back()
 *  호출하는 곳 : w32_waveInStop(), w32_waveInReset()
 *  호출하는 함수 : Lock(), wavein_pop(), Unlock(), wavein_tell()
 */
static void wavein_give_back(WAVEIN* w, BOOL all)
{
    W32_WAVEHDR* h;
    do
    {
        Lock(&w->lock);
        w->running = FALSE;
        h = wavein_pop(w);
        Unlock(&w->lock);
        if (h) wavein_tell(w, MM_WIM_DATA, h);
    } while (h && all);
}

/**
 *  소리 입력 장치의 수
 *
 *  입력   : 없음
 *  반환   : DWORD - 쓸 수 있는 USB 마이크가 있으면 1
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetNumDevs()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : USB_Mic_GetState()
 */
DWORD WIN32_ABI w32_waveInGetNumDevs(void)
{
    int state = USB_Mic_GetState(0, 0, 0, 0);
    return state != MIC_STATE_NONE && state != MIC_STATE_WRONG_PORT ? 1 : 0;
}

/**
 *  소리 입력 장치의 이름과 지원 형식 채우기
 *
 *  입력   : devId (QWORD) - 장치 번호 (0 또는 -1)
 *           cb (DWORD) - caps의 크기
 *           wide (BOOL) - TRUE면 이름을 UTF-16으로 쓴다
 *  출력   : caps (BYTE*) - WAVEINCAPS
 *  반환   : DWORD - 0 성공, 2 없는 장치, 11 잘못된 값
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetDevCapsA() → wavein_caps()
 *  호출하는 곳 : w32_waveInGetDevCapsA(), w32_waveInGetDevCapsW()
 *  호출하는 함수 : USB_Mic_GetState(), memset(), memcpy()
 */
static DWORD wavein_caps(QWORD devId, BYTE* caps, DWORD cb, BOOL wide)
{
    BYTE full[80];                      // mid, pid, version, name[32], formats, channels, reserved
    char name[32];
    int i, at = wide ? 72 : 40, state = USB_Mic_GetState(name, sizeof(name), 0, 0);
    if (state == MIC_STATE_NONE || state == MIC_STATE_WRONG_PORT || (devId != 0 && (DWORD)devId != 0xFFFFFFFFU)) return MMERR_BADDEVICE;
    if (!caps) return MMERR_INVALPARAM;
    memset(full, 0, sizeof(full));
    full[0] = 1; full[5] = 1;           // Microsoft, version 1.0
    for (i = 0; i < 31 && name[i]; i++) full[8 + i * (wide ? 2 : 1)] = (BYTE)name[i];
    *(DWORD*)(full + at) = 0x000FFFFF;  // 11025..96000 Hz, mono and stereo, 8 and 16 bit
    *(WORD*)(full + at + 4) = 2;
    if (cb > (DWORD)(at + 8)) cb = at + 8;
    memcpy(caps, full, cb);
    return 0;
}

/**
 *  소리 입력 장치의 정보 얻기
 *
 *  입력   : devId (QWORD) - 장치 번호
 *           cb (DWORD) - caps의 크기
 *  출력   : caps (BYTE*) - WAVEINCAPSA
 *  반환   : DWORD - 0 성공, 2 없는 장치, 11 잘못된 값
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetDevCapsA()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_caps()
 */
DWORD WIN32_ABI w32_waveInGetDevCapsA(QWORD devId, BYTE* caps, DWORD cb) { return wavein_caps(devId, caps, cb, FALSE); }

/**
 *  소리 입력 장치의 정보 얻기 (이름이 UTF-16)
 *
 *  입력   : devId (QWORD) - 장치 번호
 *           cb (DWORD) - caps의 크기
 *  출력   : caps (BYTE*) - WAVEINCAPSW
 *  반환   : DWORD - 0 성공, 2 없는 장치, 11 잘못된 값
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetDevCapsW()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_caps()
 */
DWORD WIN32_ABI w32_waveInGetDevCapsW(QWORD devId, BYTE* caps, DWORD cb) { return wavein_caps(devId, caps, cb, TRUE); }

/**
 *  소리 입력 열기
 *
 *  기능   : 8비트나 16비트, 1채널이나 2채널, 4000~96000Hz의 PCM을 받는다. 장치의 형식과 다르면 바꾸어 준다
 *  입력   : devId (DWORD) - 장치 번호 (0 또는 -1)
 *           pwfx (const W32_WAVEFORMATEX*) - 받고 싶은 형식
 *           cb (QWORD) - 알릴 함수, 이벤트, 창
 *           inst (QWORD) - 함수에 넘길 값
 *           flags (DWORD) - 알리는 방법. 비트 0이 켜져 있으면 형식만 확인한다
 *  출력   : phwi (W32_HANDLE*) - 소리 입력 핸들
 *  반환   : DWORD - 0 성공, 2 장치 없음, 4 이미 열려 있음, 7 메모리 부족, 11 잘못된 값, 32 지원하지 않는 형식
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInOpen()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : Win32_GetCurrentProcess(), w32_waveInGetNumDevs(), AllocateMemory(), USB_Mic_Open(), Win32_ResolveImport(), USB_Mic_Close(), FreeMemory(), wavein_tell(), DebugLog_Write()
 */
DWORD WIN32_ABI w32_waveInOpen(W32_HANDLE* phwi, DWORD devId, const W32_WAVEFORMATEX* pwfx, QWORD cb, QWORD inst, DWORD flags)
{
    WIN32_PROCESS* process = Win32_GetCurrentProcess();
    W32_HANDLE (WIN32_ABI *createThread)(void*, QWORD, W32_THREADPROC, void*, DWORD, DWORD*);
    W32_BOOL (WIN32_ABI *closeHandle)(W32_HANDLE);
    W32_HANDLE thread;
    WAVEIN* w;
    WORD tag;
    if (!process || !pwfx) return MMERR_INVALPARAM;
    if ((devId != 0 && devId != 0xFFFFFFFFU) || !w32_waveInGetNumDevs()) return MMERR_BADDEVICE;
    tag = pwfx->wFormatTag;
    // WAVEFORMATEXTENSIBLE: the real format starts the GUID behind the structure
    if (tag == 0xFFFE && pwfx->cbSize >= 22) tag = *(const WORD*)((const BYTE*)pwfx + 24);
    if (tag != 1 || (pwfx->nChannels != 1 && pwfx->nChannels != 2) || (pwfx->wBitsPerSample != 8 && pwfx->wBitsPerSample != 16) ||
        pwfx->nSamplesPerSec < 4000 || pwfx->nSamplesPerSec > 96000) return WAVERR_BADFORMAT;
    // [비트] 비트 0(WAVE_FORMAT_QUERY) : 열지 않고 형식만 묻는다
    if (flags & WAVE_FORMAT_QUERY) return 0;
    if (!phwi) return MMERR_INVALPARAM;
    if (process->waveIn) return MMERR_ALLOCATED;

    w = (WAVEIN*)AllocateMemory(sizeof(WAVEIN));
    if (!w) return MMERR_NOMEM;
    memset(w, 0, sizeof(WAVEIN));
    InitializeMutex(&w->lock);
    w->channels = pwfx->nChannels; w->bits = pwfx->wBitsPerSample; w->rate = pwfx->nSamplesPerSec;
    w->callback = cb; w->inst = inst; w->flags = flags;
    w->listener = USB_Mic_Open();
    if (w->listener < 0) { FreeMemory(w); return MMERR_ALLOCATED; }
    process->waveIn = w;
    createThread = Win32_ResolveImport("kernel32.dll", "CreateThread");
    closeHandle = Win32_ResolveImport("kernel32.dll", "CloseHandle");
    thread = createThread ? createThread(0, 0, wavein_thread, w, 0, 0) : 0;
    if (!thread)
    {
        USB_Mic_Close(w->listener);
        process->waveIn = 0;
        FreeMemory(w);
        return MMERR_NOMEM;
    }
    if (closeHandle) closeHandle(thread);
    DebugLog_Write("WAVEIN", "open %uHz ch=%u bits=%u flags=0x%X", w->rate, w->channels, w->bits, flags);
    *phwi = H_WAVEIN;
    wavein_tell(w, MM_WIM_OPEN, 0);
    return 0;
}

/**
 *  버퍼를 쓸 준비하기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *           pwh (W32_WAVEHDR*) - 버퍼
 *           cb (DWORD) - 구조체의 크기 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들, 11 잘못된 값
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInPrepareHeader()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get()
 */
DWORD WIN32_ABI w32_waveInPrepareHeader(W32_HANDLE hwi, W32_WAVEHDR* pwh, DWORD cb)
{
    (void)cb;
    if (!wavein_get(hwi)) return MMERR_INVALHANDLE;
    if (!pwh || !pwh->lpData) return MMERR_INVALPARAM;
    // [비트] 준비됐다는 표시만 남긴다
    if (!(pwh->dwFlags & WHDR_INQUEUE)) pwh->dwFlags = WHDR_PREPARED;
    return 0;
}

/**
 *  버퍼의 준비 풀기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들 (받기만 하고 쓰지 않는다)
 *           pwh (W32_WAVEHDR*) - 버퍼
 *           cb (DWORD) - 구조체의 크기 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 0 성공, 11 잘못된 값, 33 아직 줄에 있음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInUnprepareHeader()
 *  등록된 표 : gs_vDXExports
 */
DWORD WIN32_ABI w32_waveInUnprepareHeader(W32_HANDLE hwi, W32_WAVEHDR* pwh, DWORD cb)
{
    (void)hwi; (void)cb;
    if (!pwh) return MMERR_INVALPARAM;
    if (pwh->dwFlags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    // [비트] 준비됐다는 표시를 지운다
    pwh->dwFlags &= ~(DWORD)WHDR_PREPARED;
    return 0;
}

/**
 *  채울 버퍼를 줄의 끝에 넣기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *           pwh (W32_WAVEHDR*) - 준비된 버퍼
 *           cb (DWORD) - 구조체의 크기 (받기만 하고 쓰지 않는다)
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들, 11 잘못된 값, 33 이미 줄에 있음, 34 준비하지 않음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInAddBuffer()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get(), Lock(), Unlock()
 */
DWORD WIN32_ABI w32_waveInAddBuffer(W32_HANDLE hwi, W32_WAVEHDR* pwh, DWORD cb)
{
    WAVEIN* w = wavein_get(hwi);
    DWORD result = 0;
    (void)cb;
    if (!w) return MMERR_INVALHANDLE;
    if (!pwh || !pwh->lpData || pwh->dwBufferLength < (DWORD)w->channels * w->bits / 8) return MMERR_INVALPARAM;
    Lock(&w->lock);
    if (pwh->dwFlags & WHDR_INQUEUE) result = WAVERR_STILLPLAYING;
    else if (!(pwh->dwFlags & WHDR_PREPARED)) result = WAVERR_UNPREPARED;
    else
    {
        // [비트] 다 됐다는 표시를 끄고 줄에 있다는 표시를 켠다
        pwh->dwFlags = (pwh->dwFlags & ~WHDR_DONE) | WHDR_INQUEUE;
        pwh->dwBytesRecorded = 0;
        pwh->lpNext = 0;
        if (w->tail) w->tail->lpNext = pwh;
        else w->head = pwh;
        w->tail = pwh;
    }
    Unlock(&w->lock);
    return result;
}

/**
 *  받기 시작. 그 전의 소리는 버린다
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInStart()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get(), Lock(), USB_Mic_Read(), Unlock()
 */
DWORD WIN32_ABI w32_waveInStart(W32_HANDLE hwi)
{
    WAVEIN* w = wavein_get(hwi);
    if (!w) return MMERR_INVALHANDLE;
    Lock(&w->lock);
    if (!w->running)
    {
        USB_Mic_Read(w->listener, 0, 0, 0);
        w->inCount = 0;
        memset(&w->resampler, 0, sizeof(w->resampler));
        w->running = TRUE;
    }
    Unlock(&w->lock);
    return 0;
}

/**
 *  받기 멈추기. 채우던 버퍼는 지금까지의 소리로 돌려준다
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInStop()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get(), wavein_give_back()
 */
DWORD WIN32_ABI w32_waveInStop(W32_HANDLE hwi)
{
    WAVEIN* w = wavein_get(hwi);
    if (!w) return MMERR_INVALHANDLE;
    if (w->running) wavein_give_back(w, FALSE);
    return 0;
}

/**
 *  받기를 멈추고 기다리는 버퍼를 모두 돌려주기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInReset()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get(), wavein_give_back()
 */
DWORD WIN32_ABI w32_waveInReset(W32_HANDLE hwi)
{
    WAVEIN* w = wavein_get(hwi);
    if (!w) return MMERR_INVALHANDLE;
    wavein_give_back(w, TRUE);
    w->bytes = 0;
    return 0;
}

/**
 *  소리 입력 닫기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들, 33 기다리는 버퍼가 있음(waveInReset을 먼저 불러야 한다)
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInClose()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get(), Sleep(), wavein_tell(), WaveIn_Cleanup()
 */
DWORD WIN32_ABI w32_waveInClose(W32_HANDLE hwi)
{
    WAVEIN* w = wavein_get(hwi);
    if (!w) return MMERR_INVALHANDLE;
    if (w->head) return WAVERR_STILLPLAYING;
    w->closing = TRUE;
    while (!w->ended) Sleep(1);
    wavein_tell(w, MM_WIM_CLOSE, 0);
    WaveIn_Cleanup(Win32_GetCurrentProcess());
    return 0;
}

/**
 *  지금까지 받은 양 얻기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *           cb (DWORD) - mmtime의 크기
 *  출력   : mmtime (DWORD*) - MMTIME. 첫 값이 원하는 단위(1 밀리초, 2 표본, 4 바이트)이고 다음 값이 결과
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들, 11 잘못된 값
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetPosition()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get()
 */
DWORD WIN32_ABI w32_waveInGetPosition(W32_HANDLE hwi, DWORD* mmtime, DWORD cb)
{
    WAVEIN* w = wavein_get(hwi);
    QWORD samples;
    if (!w) return MMERR_INVALHANDLE;
    if (!mmtime || cb < 8) return MMERR_INVALPARAM;
    samples = w->bytes / ((DWORD)w->channels * w->bits / 8);
    if (mmtime[0] == 1) mmtime[1] = (DWORD)(samples * 1000 / w->rate);
    else if (mmtime[0] == 2) mmtime[1] = (DWORD)samples;
    else { mmtime[0] = 4; mmtime[1] = (DWORD)w->bytes; }
    return 0;
}

/**
 *  소리 입력의 장치 번호 얻기
 *
 *  입력   : hwi (W32_HANDLE) - 소리 입력 핸들
 *  출력   : id (DWORD*) - 항상 0
 *  반환   : DWORD - 0 성공, 5 잘못된 핸들
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetID()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : wavein_get()
 */
DWORD WIN32_ABI w32_waveInGetID(W32_HANDLE hwi, DWORD* id)
{
    if (!wavein_get(hwi)) return MMERR_INVALHANDLE;
    if (id) *id = 0;
    return 0;
}

/**
 *  오류 번호의 설명 얻기
 *
 *  입력   : err (DWORD) - 오류 번호
 *           cch (DWORD) - text의 크기
 *  출력   : text (char*) - 설명
 *  반환   : DWORD - 0 성공, 11 잘못된 값
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetErrorTextA()
 *  등록된 표 : gs_vDXExports
 */
DWORD WIN32_ABI w32_waveInGetErrorTextA(DWORD err, char* text, DWORD cch)
{
    const char* s = err == 0 ? "No error." : err == MMERR_BADDEVICE ? "There is no microphone." :
                    err == MMERR_ALLOCATED ? "The microphone is already in use." :
                    err == WAVERR_BADFORMAT ? "The format is not supported." : "The sound input failed.";
    DWORD i;
    if (!text || !cch) return MMERR_INVALPARAM;
    for (i = 0; i < cch - 1 && s[i]; i++) text[i] = s[i];
    text[i] = 0;
    return 0;
}

/**
 *  마이크의 상태 알아보기 (JG OS 전용)
 *
 *  입력   : cap (int) - name의 크기
 *  출력   : name (char*) - 장치 이름, rate (DWORD*) - 1초의 표본 수, channels (int*) - 채널 수
 *  반환   : int - 0 없음, 1 쓸 수 있음, 2 켜져 있음, 3 USB 3 포트가 아님, 4 켜지 못함
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_JG_MicInfo()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : USB_Mic_GetState()
 */
int WIN32_ABI w32_JG_MicInfo(char* name, int cap, DWORD* rate, int* channels) { return USB_Mic_GetState(name, cap, rate, channels); }

/**
 *  마이크 소리의 크기를 얻거나 바꾸기 (JG OS 전용, 모든 프로그램에 적용)
 *
 *  입력   : percent (int) - 25~800, 음수면 묻기만 한다
 *  반환   : int - 지금의 크기
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_JG_MicGain()
 *  등록된 표 : gs_vDXExports
 *  호출하는 함수 : USB_Mic_SetGain()
 */
int WIN32_ABI w32_JG_MicGain(int percent) { return USB_Mic_SetGain(percent); }

/**
 *  소리 입력의 자원 돌려주기. 스레드가 끝난 뒤에 부른다
 *
 *  입력   : process (WIN32_PROCESS*) - 프로그램
 *  반환   : 없음
 *  콜스택 : … → Win32_CleanupProcess() → win32_free_process() → WaveIn_Cleanup()
 *  호출하는 곳 : win32_free_process(), w32_waveInClose()
 *  호출하는 함수 : USB_Mic_Close(), FreeMemory()
 */
void WaveIn_Cleanup(WIN32_PROCESS* process)
{
    WAVEIN* w = process ? (WAVEIN*)process->waveIn : 0;
    if (!w) return;
    process->waveIn = 0;
    USB_Mic_Close(w->listener);
    FreeMemory(w);
}
