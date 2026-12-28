/**
 *  파일 : USB/usb_mic.c
 *
 *  전체 기능 : USB 마이크로 소리 받기
 *    듣는 프로그램이 있는 동안에만 마이크를 켠다. 태스크 하나가 장치에서 온 소리를 16비트 스테레오로 바꾸어 고리 버퍼에 쌓고,
 *    듣는 쪽은 저마다 읽은 위치를 가지고 꺼내 간다. 마이크를 뽑았다가 다시 꽂으면 이어서 받는다
 *
 *  이 파일을 쓰는 곳 : WIN32/WaveIn.c, ConsoleShell.c
 */
#include "usb_mic.h"
#include "usb_mic_format.h"
#include "usb_audio.h"
#include "usb_hc.h"
#include "xhci.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"
#include "../Task.h"
#include "../Synchronization.h"
#include "../UserSettings.h"

#define MIC_RING_FRAMES  131072     // 2.7 seconds at 48000 Hz
#define MIC_RAW_SIZE     65536
#define MIC_LISTENERS    8

typedef struct
{
    BOOL  used;
    QWORD pos;                      // next frame to read
} MIC_LISTENER;

static MUTEX_CREATE(gs_micLock);
static MIC_LISTENER   gs_micListeners[MIC_LISTENERS];
static BOOL           gs_micTask;           // the task is running
static short*         gs_micRing;           // frames of two samples
static QWORD          gs_micWritten;        // frames since the ring was made
static DWORD          gs_micRate;           // of what is in the ring
static BYTE*          gs_micRaw;
static DWORD          gs_micRawUsed;        // incomplete frame of the last packets
static xhci_isochIn_t gs_micIsoch;
static usb_device_t*  gs_micDevice;         // held while it runs
static MIC_FORMAT     gs_micFormat;
static usb_device_t*  gs_micFailed;         // did not start: not tried again until it is replaced
static DWORD          gs_micPeak;

/**
 *  쓸 수 있는 마이크 찾기 (xHCI에 연결된 것을 먼저)
 *
 *  입력   : 없음
 *  반환   : usb_audio_device_t* - 장치, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInOpen() → USB_Mic_Open() → mic_find()
 *           또는 (태스크) mic_task() → mic_start() → mic_find()
 *  호출하는 곳 : mic_start(), USB_Mic_GetState(), USB_Mic_Open()
 *  호출하는 함수 : USB_Audio_GetDevice()
 */
static usb_audio_device_t* mic_find(void)
{
    usb_audio_device_t *a, *other = 0;
    int i;
    for (i = 0; (a = USB_Audio_GetDevice(i)) != 0; i++)
    {
        if (!a->active || !a->hasInStream || !a->inEndpoint)
            continue;
        if (a->device && a->device->port && a->device->port->type == &USB_XHCI)
            return a;
        if (!other) other = a;
    }
    return other;
}

/**
 *  마이크의 음소거 풀기. 음량이 가장 작은 값으로 되어 있으면 가운데로 올린다
 *
 *  입력   : dev (usb_device_t*) - USB 장치
 *           f (const MIC_FORMAT*) - 고른 형식
 *  반환   : 없음
 *  콜스택 : (태스크) mic_task() → mic_start() → mic_unmute()
 *  호출하는 곳 : mic_start()
 *  호출하는 함수 : usb_controlOut(), usb_controlIn(), DebugLog_Write()
 */
static void mic_unmute(usb_device_t* dev, const MIC_FORMAT* f)
{
    BYTE off = 0;
    short low = 0, high = 0, now = 0;
    // [비트] 비트 15~8 = 음량 유닛 번호, 비트 7~0 = 인터페이스 번호
    uint16_t unit = (uint16_t)((f->featureUnitId << 8) | f->acInterfaceNum);
    if (!f->featureUnitId) return;
    usb_controlOut(dev, &off, 0x21, UAC_SET_CUR, UAC_FU_MUTE_CONTROL, 0, unit, 1);
    if (f->uac2) return; // its volume starts at a usable value and has another request format
    if (usb_controlIn(dev, &now, 0xA1, UAC_GET_CUR, UAC_FU_VOLUME_CONTROL, 0, unit, 2) &&
        usb_controlIn(dev, &low, 0xA1, UAC_GET_MIN, UAC_FU_VOLUME_CONTROL, 0, unit, 2) &&
        usb_controlIn(dev, &high, 0xA1, UAC_GET_MAX, UAC_FU_VOLUME_CONTROL, 0, unit, 2) && high > low)
    {
        DebugLog_Write("USBMIC", "volume now=%d min=%d max=%d (1/256 dB)", now, low, high);
        if (now <= low)
        {
            now = (short)(((int)low + high) / 2);
            usb_controlOut(dev, &now, 0x21, UAC_SET_CUR, UAC_FU_VOLUME_CONTROL, 0, unit, 2);
        }
    }
}

/**
 *  마이크 켜기
 *
 *  입력   : 없음
 *  반환   : BOOL - 켰으면 TRUE
 *  콜스택 : (태스크) mic_task() → mic_start()
 *  호출하는 곳 : mic_task()
 *  호출하는 함수 : mic_find(), usb_acquireDevicePtr(), usb_setInterface(), usb_controlOut(), usb_controlIn(), mic_unmute(), xhci_isochStart(), usb_releaseDevice(), DebugLog_Write()
 */
static BOOL mic_start(void)
{
    usb_audio_device_t* a = mic_find();
    usb_device_t* dev = a ? a->device : 0;
    if (!dev || dev == gs_micFailed || !usb_acquireDevicePtr(dev))
        return FALSE;
    MIC_FORMAT f = a->mic;
    usb_endpoint_t* ep = a->inEndpoint;
    DWORD rate = 0;
    BOOL ok = FALSE;

    if (dev->port->type == &USB_XHCI)
    {
        usb_setInterface(dev, 0, f.interfaceNum);
        if (f.uac2 && f.clockId)
        {
            // [비트] 비트 15~8 = 시계의 번호, 비트 7~0 = 인터페이스 번호
            uint16_t clock = (uint16_t)((f.clockId << 8) | f.acInterfaceNum);
            // Request CUR (1), control 1 = sampling frequency
            usb_controlOut(dev, &f.rate, 0x21, 1, 1, 0, clock, 4);
            if (usb_controlIn(dev, &rate, 0xA1, 1, 1, 0, clock, 4) && rate >= 4000 && rate <= 384000)
                f.rate = rate;
        }
        usb_setInterface(dev, f.altSetting, f.interfaceNum);
        if (!f.uac2 && f.rateControl)
        {
            // [비트] 낮은 바이트가 먼저인 3바이트를 보낸다 (변수의 앞 3바이트)
            rate = f.rate;
            usb_controlOut(dev, &rate, 0x22, UAC_SET_CUR, UAC_EP_SAMPLING_FREQ_CTRL, 0, f.epAddr, 3);
            rate = 0;
            if (usb_controlIn(dev, &rate, 0xA2, UAC_GET_CUR, UAC_EP_SAMPLING_FREQ_CTRL, 0, f.epAddr, 3) &&
                rate >= 4000 && rate <= 192000)
                f.rate = rate;
        }
        mic_unmute(dev, &f);
        ep->mps = f.epMps;
        ep->interval = f.epInterval ? f.epInterval : 1;
        ok = !dev->gone && xhci_isochStart(&gs_micIsoch, dev, ep);
    }
    DebugLog_Write("USBMIC", "START ok=%d %04X:%04X if=%u alt=%u ep=0x%X mps=%u iv=%u %uHz ch=%u bytes=%u uac2=%d fu=%u term=0x%X",
                   ok ? 1 : 0, dev->vendor, dev->product, f.interfaceNum, f.altSetting, f.epAddr, f.epMps, f.epInterval,
                   f.rate, f.channels, f.subframeSize, f.uac2 ? 1 : 0, f.featureUnitId, f.terminalType);
    if (!ok)
    {
        if (!dev->gone) gs_micFailed = dev;
        usb_releaseDevice(dev);
        return FALSE;
    }
    gs_micFormat = f;
    gs_micRate = f.rate;
    gs_micRawUsed = 0;
    __atomic_store_n(&gs_micDevice, dev, __ATOMIC_RELEASE);
    return TRUE;
}

/**
 *  마이크 끄기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : (태스크) mic_task() → mic_stop()
 *  호출하는 곳 : mic_task()
 *  호출하는 함수 : DebugLog_Write(), xhci_isochStop(), usb_setInterface(), usb_releaseDevice()
 */
static void mic_stop(void)
{
    usb_device_t* dev = gs_micDevice;
    if (!dev) return;
    DebugLog_Write("USBMIC", "STOP gone=%d packets=%u missed=%u errors=%u", dev->gone ? 1 : 0,
                   gs_micIsoch.rd, gs_micIsoch.missed, gs_micIsoch.errors);
    xhci_isochStop(&gs_micIsoch);
    if (!dev->gone)
        usb_setInterface(dev, 0, gs_micFormat.interfaceNum); // no bandwidth, the light of the microphone goes off
    gs_micDevice = 0;
    usb_releaseDevice(dev);
}

/**
 *  마이크 태스크의 본문. 듣는 프로그램이 없어지면 마이크를 끄고 끝난다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInOpen() → USB_Mic_Open() → (태스크) mic_task()
 *  호출하는 곳 : USB_Mic_Open()(태스크로 만든다)
 *  호출하는 함수 : Lock(), Unlock(), Sleep(), GetTickCount(), mic_start(), mic_stop(), xhci_isochRead(), Mic_ToStereo16(), FreeMemory(), ExitTask()
 */
static void mic_task(void)
{
    static short vsPart[512 * 2];
    QWORD next = 0, last = GetTickCount();
    for (;;)
    {
        int i, got;
        BOOL wanted = FALSE;
        Lock(&gs_micLock);
        for (i = 0; i < MIC_LISTENERS; i++) wanted |= gs_micListeners[i].used;
        if (!wanted)
        {
            mic_stop();
            FreeMemory(gs_micRing); FreeMemory(gs_micRaw);
            gs_micRing = 0; gs_micRaw = 0;
            gs_micTask = FALSE;
            Unlock(&gs_micLock);
            ExitTask();
        }
        if (!gs_micDevice)
        {
            // Not there (any more): look twice a second for one that is connected
            if (GetTickCount() >= next)
            {
                next = GetTickCount() + 500;
                last = GetTickCount();
                mic_start();
            }
            Unlock(&gs_micLock);
            Sleep(20);
            continue;
        }

        got = xhci_isochRead(&gs_micIsoch, gs_micRaw + gs_micRawUsed, MIC_RAW_SIZE - gs_micRawUsed);
        if (got > 0)
        {
            DWORD frameBytes = (DWORD)gs_micFormat.channels * gs_micFormat.subframeSize;
            DWORD total = gs_micRawUsed + (DWORD)got, frames = total / frameBytes, done = 0;
            last = GetTickCount();
            while (done < frames)
            {
                DWORD part = frames - done > 512 ? 512 : frames - done, f;
                DWORD peak = Mic_ToStereo16(gs_micRaw + done * frameBytes, part, gs_micFormat.channels,
                                            gs_micFormat.subframeSize, g_stUserSettings.iMicGain, vsPart);
                if (peak > gs_micPeak) gs_micPeak = peak;
                for (f = 0; f < part; f++)
                {
                    DWORD at = (DWORD)((gs_micWritten + f) % MIC_RING_FRAMES);
                    gs_micRing[at * 2] = vsPart[f * 2];
                    gs_micRing[at * 2 + 1] = vsPart[f * 2 + 1];
                }
                gs_micWritten += part;
                done += part;
            }
            gs_micRawUsed = total - frames * frameBytes;
            for (i = 0; i < (int)gs_micRawUsed; i++) gs_micRaw[i] = gs_micRaw[frames * frameBytes + i];
        }
        else if (got < 0 || GetTickCount() - last > 2000)
        {
            // Unplugged, or silent for so long that starting it again may help
            mic_stop();
            next = GetTickCount() + (got < 0 ? 200 : 1000);
        }
        Unlock(&gs_micLock);
        Sleep(4);
    }
}

/**
 *  마이크가 있는지와 이름, 형식 알아보기
 *
 *  입력   : cap (int) - name의 크기
 *  출력   : name (char*) - 장치 이름 (0 가능)
 *           rate (DWORD*) - 1초의 표본 수 (0 가능)
 *           channels (int*) - 채널 수 (0 가능)
 *  반환   : int - MIC_STATE_...
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInGetNumDevs() → USB_Mic_GetState()
 *  호출하는 곳 : USB_Mic_Open(), USB_Mic_PrintInfo(), w32_waveInGetNumDevs(), waveIn_caps(), w32_JG_MicInfo()
 *  호출하는 함수 : mic_find(), usb_acquireDevicePtr(), usb_releaseDevice()
 */
int USB_Mic_GetState(char* name, int cap, DWORD* rate, int* channels)
{
    usb_audio_device_t* a = mic_find();
    usb_device_t* dev = a ? a->device : 0;
    int state = MIC_STATE_READY;
    if (name && cap > 0) name[0] = 0;
    if (rate) *rate = 0;
    if (channels) *channels = 0;
    if (!dev || !usb_acquireDevicePtr(dev))
        return MIC_STATE_NONE;
    if (name && cap > 0)
    {
        const char* from = dev->productName[0] ? dev->productName : "USB Microphone";
        int i;
        for (i = 0; i < cap - 1 && i < (from == dev->productName ? (int)sizeof(dev->productName) : 32) && from[i]; i++) name[i] = from[i];
        name[i] = 0;
    }
    if (rate) *rate = gs_micDevice == dev ? gs_micRate : a->mic.rate;
    if (channels) *channels = a->mic.channels;
    if (dev->port->type != &USB_XHCI) state = MIC_STATE_WRONG_PORT;
    else if (gs_micDevice == dev) state = MIC_STATE_RUNNING;
    else if (gs_micFailed == dev) state = MIC_STATE_FAILED;
    usb_releaseDevice(dev);
    return state;
}

/**
 *  마이크 듣기 시작. 처음 듣는 쪽이면 마이크를 켜는 태스크를 만든다
 *
 *  입력   : 없음
 *  반환   : int - 듣는 쪽의 번호, 마이크가 없거나 자리가 없으면 -1
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInOpen() → USB_Mic_Open()
 *           또는 … → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Mic_Open()
 *  호출하는 곳 : w32_waveInOpen(), UsbAudioCmd()
 *  호출하는 함수 : USB_Mic_GetState(), Lock(), AllocateMemory(), CreateTask(), FreeMemory(), Unlock()
 */
int USB_Mic_Open(void)
{
    int i, found = -1, state = USB_Mic_GetState(0, 0, 0, 0);
    if (state == MIC_STATE_NONE || state == MIC_STATE_WRONG_PORT)
        return -1;
    Lock(&gs_micLock);
    gs_micFailed = 0; // the user tries it again
    for (i = 0; i < MIC_LISTENERS && found < 0; i++)
        if (!gs_micListeners[i].used) found = i;
    if (found >= 0 && !gs_micTask)
    {
        gs_micRing = (short*)AllocateMemory(MIC_RING_FRAMES * 4);
        gs_micRaw = (BYTE*)AllocateMemory(MIC_RAW_SIZE);
        gs_micWritten = 0;
        gs_micTask = TRUE;
        // A process of its own: a thread would end together with the program that listened first
        if (!gs_micRing || !gs_micRaw ||
            !CreateTask(TASK_FLAGS_HIGH | TASK_FLAGS_PROCESS | TASK_FLAGS_SYSTEM, 0, 0, (QWORD)mic_task, TASK_LOADBALANCINGID))
        {
            if (gs_micRing) FreeMemory(gs_micRing);
            if (gs_micRaw) FreeMemory(gs_micRaw);
            gs_micRing = 0; gs_micRaw = 0;
            gs_micTask = FALSE;
            found = -1;
        }
    }
    if (found >= 0)
    {
        gs_micListeners[found].pos = gs_micWritten;
        gs_micListeners[found].used = TRUE;
    }
    Unlock(&gs_micLock);
    return found;
}

/**
 *  마이크 듣기 끝내기. 마지막이면 태스크가 마이크를 끈다
 *
 *  입력   : listener (int) - USB_Mic_Open()이 준 번호
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveInClose() → WaveIn_Cleanup() → USB_Mic_Close()
 *  호출하는 곳 : WaveIn_Cleanup(), UsbAudioCmd()
 *  호출하는 함수 : Lock(), Unlock()
 */
void USB_Mic_Close(int listener)
{
    if (listener < 0 || listener >= MIC_LISTENERS) return;
    Lock(&gs_micLock);
    gs_micListeners[listener].used = FALSE;
    Unlock(&gs_micLock);
}

/**
 *  그동안 들어온 소리 꺼내기 (기다리지 않는다)
 *
 *  기능   : 2.7초 넘게 꺼내지 않으면 오래된 소리는 버린다
 *  입력   : listener (int) - USB_Mic_Open()이 준 번호
 *           frames (int) - 꺼낼 프레임 수
 *  출력   : out (short*) - 16비트 스테레오. 0이면 지금까지의 소리를 버리기만 한다
 *           rate (DWORD*) - 1초의 표본 수
 *  반환   : int - 꺼낸 프레임 수
 *  콜스택 : Win32 앱의 스레드 wavein_thread() → USB_Mic_Read()
 *  호출하는 곳 : wavein_thread(), UsbAudioCmd()
 *  호출하는 함수 : Lock(), Unlock()
 */
int USB_Mic_Read(int listener, short* out, int frames, DWORD* rate)
{
    int n = 0;
    if (listener < 0 || listener >= MIC_LISTENERS) return 0;
    Lock(&gs_micLock);
    MIC_LISTENER* l = &gs_micListeners[listener];
    if (l->used && gs_micRing)
    {
        if (!out) l->pos = gs_micWritten;
        if (gs_micWritten - l->pos > MIC_RING_FRAMES) l->pos = gs_micWritten - MIC_RING_FRAMES;
        while (n < frames && l->pos < gs_micWritten)
        {
            DWORD at = (DWORD)(l->pos++ % MIC_RING_FRAMES);
            out[n * 2] = gs_micRing[at * 2];
            out[n * 2 + 1] = gs_micRing[at * 2 + 1];
            n++;
        }
        if (rate) *rate = gs_micRate;
    }
    Unlock(&gs_micLock);
    return n;
}

/**
 *  마이크 소리의 크기를 얻거나 바꾸기 (설정 파일에 남는다)
 *
 *  입력   : percent (int) - 100 = 그대로. 음수면 묻기만 한다
 *  반환   : int - 지금의 크기
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_JG_MicGain() → USB_Mic_SetGain()
 *  호출하는 곳 : w32_JG_MicGain()
 */
int USB_Mic_SetGain(int percent)
{
    if (percent >= 0)
        g_stUserSettings.iMicGain = percent < MIC_GAIN_MIN ? MIC_GAIN_MIN : percent > MIC_GAIN_MAX ? MIC_GAIN_MAX : percent;
    return g_stUserSettings.iMicGain;
}

/**
 *  마이크의 상태 출력 (콘솔 명령)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : … → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd() → USB_Mic_PrintInfo()
 *  호출하는 곳 : UsbAudioCmd()
 *  호출하는 함수 : USB_Mic_GetState(), printf()
 */
void USB_Mic_PrintInfo(void)
{
    static const char* vpcState[] = { "none", "ready", "running", "needs a USB 3 (xHCI) port", "did not start" };
    char name[64];
    DWORD rate;
    int ch, state = USB_Mic_GetState(name, sizeof(name), &rate, &ch);
    printf("Microphone: %s %s, %u Hz, %d ch, gain %d percent\n", vpcState[state], name, rate, ch, g_stUserSettings.iMicGain);
    if (state == MIC_STATE_RUNNING)
        printf("  packets=%u missed=%u errors=%u peak=%u/32767\n", gs_micIsoch.rd, gs_micIsoch.missed, gs_micIsoch.errors, gs_micPeak);
    gs_micPeak = 0;
}
