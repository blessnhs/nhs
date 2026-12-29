/**
 *  파일 : AUDIO/hda.c
 *
 *  전체 기능 : 인텔 HD 오디오(HDA) 드라이버: 요즘 PC의 사운드 칩과 그래픽 카드의 HDMI 소리
 *    소리는 메모리의 고리(ring)에 쓰고, 컨트롤러가 48kHz 16비트 스테레오로 계속 읽어 간다. 읽는 위치(LPIB)를 보고 앞쪽에 이어 쓴다
 *    출력이 여럿이면(메인보드, 그래픽 카드) 점수가 가장 높은 것을 쓰고, 설정에서 고를 수 있다
 *    코덱에는 "동사"(verb)라는 32비트 명령을 보낸다: 코덱 번호, 노드 번호, 명령, 값
 *
 *  이 파일을 쓰는 곳 : SettingsApp.c, WIN32/Win32DirectX.c, Panel.c, WIN32/Win32API.c, UserSettings.c, Bluetooth.c, Notify.c, AUDIO/ac97.c, WIN32/Win32GUI.c, WIN32/WoW64Com.c 외 4곳
 */
#include "hda.h"
#include "driver_audio.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"
#include "../Utility.h"
#include "../Console.h"
#include "../DebugLog.h"

// Intel High Definition Audio (HDA) MMIO Registers
#define HDA_REG_GCAP        0x00    // 16-bit Global Capabilities
#define HDA_REG_GCTL        0x08    // 32-bit Global Control (bit 0 = CRST)
#define HDA_REG_STATESTS    0x0E    // 16-bit State Change Status (codec bitmask)
#define HDA_REG_INTCTL      0x20    // 32-bit Interrupt Control
#define HDA_REG_CORBLBASE   0x40    // 32-bit command ring, upper half at +4
#define HDA_REG_CORBWP      0x48
#define HDA_REG_CORBRP      0x4A    // bit 15 = reset
#define HDA_REG_CORBCTL     0x4C    // bit 1 = run
#define HDA_REG_CORBSIZE    0x4E
#define HDA_REG_RIRBLBASE   0x50
#define HDA_REG_RIRBWP      0x58    // bit 15 = reset
#define HDA_REG_RINTCNT     0x5A
#define HDA_REG_RIRBCTL     0x5C
#define HDA_REG_RIRBSTS     0x5D
#define HDA_REG_RIRBSIZE    0x5E
#define HDA_REG_ICW         0x60    // 32-bit Immediate Command Write
#define HDA_REG_IRR         0x64    // 32-bit Immediate Response Read
#define HDA_REG_ICS         0x68    // 16-bit Immediate Command Status (bit 0=ICB, bit 1=IRV)

// Stream Descriptor Register Offsets (relative to stream base)
#define HDA_SD_CTL          0x00    // 24-bit (bit 0=SRST, bit 1=RUN, bits 23:20=STRM)
#define HDA_SD_STS          0x03    // 8-bit Status
#define HDA_SD_LPIB         0x04    // 32-bit Link Position in Buffer (hardware DMA read byte offset)
#define HDA_SD_CBL          0x08    // 32-bit Cyclic Buffer Length
#define HDA_SD_LVI          0x0C    // 16-bit Last Valid Index
#define HDA_SD_FMT          0x12    // 16-bit Stream Format
#define HDA_SD_BDPL         0x18    // 32-bit BDL Pointer Low
#define HDA_SD_BDPU         0x1C    // 32-bit BDL Pointer High

// HDA Codec Verbs
#define HDA_VERB_GET_PARAM          0xF00
#define HDA_VERB_SET_STREAM_FMT     0x200
#define HDA_VERB_SET_AMP_GAIN       0x300
#define HDA_VERB_SET_POWER_STATE    0x705
#define HDA_VERB_SET_CHANNEL_STREAM 0x706
#define HDA_VERB_SET_PIN_CTL        0x707
#define HDA_VERB_SET_EAPD           0x70C

#define HDA_PARAM_VENDOR_ID         0x00
#define HDA_PARAM_NODE_COUNT        0x04
#define HDA_PARAM_FUNC_GROUP_TYPE   0x05
#define HDA_PARAM_AUDIO_WIDGET_CAP  0x09

#define HDA_BDL_COUNT       16
#define HDA_BUF_BYTES       16384   // 16 * 16KB = 256KB contiguous ring (~1.365s @ 48kHz stereo 16-bit)
#define HDA_RING_BYTES      (HDA_BDL_COUNT * HDA_BUF_BYTES)
#define HDA_RING_FRAMES     (HDA_RING_BYTES / 4)
#define HDA_STREAM_TAG      1
#define HDA_FMT_48K_16_ST   0x0011  // 48kHz, 16-bit, 2 channels

#pragma pack(push, 1)
typedef struct {
    QWORD addr;
    DWORD len;
    DWORD ioc;
} HDA_BDL_ENTRY;
#pragma pack(pop)

// Every codec that can play. A PC with a graphics card has at least two: the card (HDMI) and the mainboard
#define HDA_MAX_OUTPUTS     6
typedef struct {
    volatile BYTE* mmio;
    DWORD   streamOff;
    int     codec, dac, pin;
    DWORD   vendor;
    BOOL    digital;
    int     score;
    char    info[64];
} HDA_OUTPUT;
static HDA_OUTPUT     gs_hdaOut[HDA_MAX_OUTPUTS];
static int            gs_hdaOutCount = 0;
static int            gs_hdaActive = -1;
static int            gs_hdaWanted = 0;     // 0 = automatic, else number of the output from 1
static DWORD*         gs_hdaCorb = NULL;    // command rings, used when the immediate registers do not answer
static volatile QWORD* gs_hdaRirb = NULL;
static BOOL           gs_hdaUseRings = FALSE;
static WORD           gs_hdaRirbRp = 0;

static volatile BYTE* gs_hdaMmio = NULL;
static DWORD          gs_hdaOutStreamOff = 0x80;
static BOOL           gs_hdaReady = FALSE;
static HDA_BDL_ENTRY* gs_hdaBDL = NULL;
static BYTE*          gs_hdaRing = NULL;
static BOOL           gs_hdaStreaming = FALSE;

// 소리를 내는 프로그램마다 고리를 하나씩 따로 가진다. 카드가 읽는 고리(gs_hdaRing)에는 모두 더한 값을 쓴다.
// 하나만 쓰면 두 프로그램의 소리 조각이 번갈아 이어져서 둘 다 깨진다.
// 위치는 처음부터 센 바이트 수이고, 고리 안의 자리는 HDA_RING_BYTES로 나눈 나머지다.
#define HDA_MAX_SOURCES     8
#define HDA_LEAD_BYTES      23040U  // 120ms ahead of the read cursor when a source starts (reduces PPSSPP stutter)
typedef struct {
    const void* owner;      // 누구의 소리인가 (비교만 한다)
    BYTE*       ring;       // 처음 쓸 때 받는다
    QWORD       write;      // 다음에 쓸 위치
    BOOL        active;
} HDA_SOURCE;
static HDA_SOURCE     gs_hdaSrc[HDA_MAX_SOURCES];
static QWORD          gs_hdaPlayed = 0;     // 카드가 읽은 위치
static QWORD          gs_hdaPlayedMs = 0;   // 그 위치를 읽은 때
static DWORD          gs_hdaFramesPlayed = 0;
static MUTEX          gs_hdaMutex;
static char           gs_hdaInfo[64] = "Not detected";
static volatile int   gs_hdaVolumePct = 80;
static volatile BOOL  gs_hdaMuted = FALSE;

/**
 *  음량(%)을 곱할 값(0~256)으로 바꾸기
 *
 *  입력   : 없음
 *  반환   : int - 곱할 값. 귀에 고르게 들리도록 직선과 제곱의 평균을 쓴다
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → HDA_PlayPCM() → hda_volume_gain256()
 *           또는 부트로더 → START → Main() → … → Notify_Process() → PlayPing() → HDA_PlayTone() → HDA_PlayPCM() → hda_volume_gain256()
 *  호출하는 곳 : HDA_PlayPCM()
 */
static int hda_volume_gain256(void)
{
    if (gs_hdaMuted) return 0;
    int v = gs_hdaVolumePct;
    if (v <= 0) return 0;
    if (v >= 100) return 256;
    /* Smooth perceptual blend: 50% feels like half loudness, 10% stays clearly audible */
    int lin = (v * 256) / 100;
    int quad = (v * v * 256) / 10000;
    // [비트] 두 값의 평균
    return (lin + quad) >> 1;
}

int HDA_GetGain256(void) { return hda_volume_gain256(); }

/**
 *  모든 고리를 조용하게 만들기. 쓰는 위치는 그대로 둔다 (gs_hdaMutex를 잡고 부른다)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetAudioVolume() → HDA_SetMute() → hda_clear_rings()
 *  호출하는 곳 : HDA_SetVolume(), HDA_SetMute(), hda_activate(), hda_advance()
 *  호출하는 함수 : memset()
 */
static void hda_clear_rings(void)
{
    memset(gs_hdaRing, 0, HDA_RING_BYTES);
    for (int i = 0; i < HDA_MAX_SOURCES; i++)
        if (gs_hdaSrc[i].ring) memset(gs_hdaSrc[i].ring, 0, HDA_RING_BYTES);
    __asm__ __volatile__("sfence" ::: "memory");
}

/**
 *  음량 정하기
 *
 *  입력   : pct (int) - 음량 (0~100)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetAudioVolume() → HDA_SetVolume()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → HDA_SetVolume()
 *  호출하는 곳 : OpMedia(), ProcessApplicationPanelWindowEvent(), MoveSlider(), Apply(), w32_JG_SetAudioVolume()
 *  호출하는 함수 : Lock(), hda_clear_rings(), Unlock()
 */
void HDA_SetVolume(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gs_hdaVolumePct = pct;
    if (pct > 0 && gs_hdaMuted) gs_hdaMuted = FALSE;
    if (pct == 0 && gs_hdaReady && gs_hdaRing)
    {
        Lock(&gs_hdaMutex);
        hda_clear_rings();
        Unlock(&gs_hdaMutex);
    }
}

/**
 *  지금 음량
 *
 *  입력   : 없음
 *  반환   : int - 0~100
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetAudioVolume() → HDA_GetVolume()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → HDA_GetVolume()
 *  호출하는 곳 : AC97_PlayPCM(), OpMedia(), DrawTaskbarContents(), ProcessApplicationPanelWindowEvent(), DrawSettingsUI(), MoveSlider(), SettingsAppTask(), MakeText() 외 2곳
 */
int HDA_GetVolume(void)
{
    return gs_hdaVolumePct;
}

/**
 *  음소거 켜고 끄기
 *
 *  입력   : mute (BOOL) - TRUE면 소리를 끈다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_SetAudioVolume() → HDA_SetMute()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → HDA_SetMute()
 *  호출하는 곳 : OpMedia(), ProcessApplicationPanelWindowEvent(), Click(), Apply(), w32_JG_SetAudioVolume()
 *  호출하는 함수 : Lock(), hda_clear_rings(), Unlock()
 */
void HDA_SetMute(BOOL mute)
{
    gs_hdaMuted = mute ? TRUE : FALSE;
    if (gs_hdaMuted && gs_hdaReady && gs_hdaRing)
    {
        Lock(&gs_hdaMutex);
        hda_clear_rings();
        Unlock(&gs_hdaMutex);
    }
}

/**
 *  음소거 상태인가
 *
 *  입력   : 없음
 *  반환   : BOOL - 음소거면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetAudioVolume() → HDA_IsMuted()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → HDA_IsMuted()
 *  호출하는 곳 : AC97_PlayPCM(), OpMedia(), PlayPing(), DrawTaskbarContents(), ProcessApplicationPanelWindowEvent(), DrawSettingsUI(), SettingsAppTask(), MakeText() 외 2곳
 */
BOOL HDA_IsMuted(void)
{
    return gs_hdaMuted;
}

/**
 *  컨트롤러의 8비트 레지스터 읽기
 *
 *  입력   : off (DWORD) - 레지스터의 위치
 *  반환   : BYTE - 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → HDA_WatchdogTick() → hda_rd8()
 *           또는 Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → HDA_PlayPCM() → hda_rd8()
 *  호출하는 곳 : hda_start_rings(), hda_prepare_stream(), hda_probe(), HDA_WatchdogTick(), HDA_PlayPCM()
 */
static inline BYTE  hda_rd8(DWORD off)  { return *(volatile BYTE*)(gs_hdaMmio + off); }
/**
 *  컨트롤러의 16비트 레지스터 읽기
 *
 *  입력   : off (DWORD) - 레지스터의 위치
 *  반환   : WORD - 값
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_rd16()
 *  호출하는 곳 : hda_start_rings(), hda_ring_verb(), hda_send_verb(), hda_probe()
 */
static inline WORD  hda_rd16(DWORD off) { return *(volatile WORD*)(gs_hdaMmio + off); }
/**
 *  컨트롤러의 32비트 레지스터 읽기
 *
 *  입력   : off (DWORD) - 레지스터의 위치
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → HDA_WatchdogTick() → hda_rd32()
 *           또는 Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → HDA_PlayPCM() → hda_rd32()
 *  호출하는 곳 : hda_send_verb(), hda_probe(), HDA_Stop(), HDA_WatchdogTick(), HDA_PlayPCM()
 */
static inline DWORD hda_rd32(DWORD off) { return *(volatile DWORD*)(gs_hdaMmio + off); }
/**
 *  컨트롤러의 8비트 레지스터 쓰기
 *
 *  입력   : off (DWORD) - 레지스터의 위치
 *           v (BYTE) - 값
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → HDA_PlayPCM() → hda_wr8()
 *           또는 부트로더 → START → Main() → … → Notify_Process() → PlayPing() → HDA_PlayTone() → HDA_PlayPCM() → hda_wr8()
 *  호출하는 곳 : hda_start_rings(), hda_ring_verb(), hda_prepare_stream(), hda_activate(), hda_probe(), HDA_PlayPCM()
 */
static inline void  hda_wr8(DWORD off, BYTE v)   { *(volatile BYTE*)(gs_hdaMmio + off) = v; }
/**
 *  컨트롤러의 16비트 레지스터 쓰기
 *
 *  입력   : off (DWORD) - 레지스터의 위치
 *           v (WORD) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → HDA_SelectOutput() → hda_choose() → hda_activate() → hda_prepare_stream() → hda_wr16()
 *  호출하는 곳 : hda_start_rings(), hda_ring_verb(), hda_send_verb(), hda_prepare_stream()
 */
static inline void  hda_wr16(DWORD off, WORD v)  { *(volatile WORD*)(gs_hdaMmio + off) = v; }
/**
 *  컨트롤러의 32비트 레지스터 쓰기
 *
 *  입력   : off (DWORD) - 레지스터의 위치
 *           v (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → HDA_SelectOutput() → hda_choose() → hda_activate() → hda_prepare_stream() → hda_wr32()
 *  호출하는 곳 : hda_start_rings(), hda_send_verb(), hda_prepare_stream(), hda_probe()
 */
static inline void  hda_wr32(DWORD off, DWORD v) { *(volatile DWORD*)(gs_hdaMmio + off) = v; }

/**
 *  명령 고리(CORB)와 응답 고리(RIRB) 시작하기 (한 번에 하나씩 보내는 방식이 안 되는 칩에서)
 *
 *  기능   : 256 commands and 256 answers in memory, polled. Needs the controller out of reset
 *  입력   : 없음
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_start_rings()
 *  호출하는 곳 : hda_probe()
 *  호출하는 함수 : AllocateMemory(), memset(), hda_wr8(), GetTickCount(), hda_rd8(), Pause, DebugLog_Write(), hda_wr32(), hda_wr16(), hda_rd16()
 */
static BOOL hda_start_rings(void)
{
    if (!gs_hdaCorb)
    {
        BYTE* raw = (BYTE*)AllocateMemory(4096 + 1024);
        if (!raw) return FALSE;
        // [비트] 1024의 배수로 올린다
        raw = (BYTE*)(((QWORD)raw + 1023ULL) & ~1023ULL);
        gs_hdaRirb = (volatile QWORD*)raw;          // 2 KB
        gs_hdaCorb = (DWORD*)(raw + 2048);          // 1 KB
    }
    memset((void*)gs_hdaRirb, 0, 3072);
    hda_wr8(HDA_REG_CORBCTL, 0);
    hda_wr8(HDA_REG_RIRBCTL, 0);
    QWORD t0 = GetTickCount();
    // [비트] 비트 1(실행)이 꺼질 때까지 기다린다
    while (((hda_rd8(HDA_REG_CORBCTL) | hda_rd8(HDA_REG_RIRBCTL)) & 2U) && GetTickCount() - t0 < 50ULL) Pause();
    // [비트] 비트 6 = 256칸 크기를 지원하는가
    if ((hda_rd8(HDA_REG_CORBSIZE) & 0x40U) == 0 || (hda_rd8(HDA_REG_RIRBSIZE) & 0x40U) == 0)
    {
        DebugLog_Write("HDA", "command rings of 256 entries are not supported");
        return FALSE;
    }
    hda_wr32(HDA_REG_CORBLBASE, (DWORD)(QWORD)gs_hdaCorb);
    // [비트] 주소의 위 32비트
    hda_wr32(HDA_REG_CORBLBASE + 4, (DWORD)((QWORD)gs_hdaCorb >> 32));
    hda_wr8(HDA_REG_CORBSIZE, 0x02);
    hda_wr16(HDA_REG_CORBWP, 0);
    hda_wr16(HDA_REG_CORBRP, 0x8000U);
    t0 = GetTickCount();
    // [비트] 비트 15 = 읽기 위치를 처음으로 되돌린다. 1로 읽히면 되돌려졌다
    while (!(hda_rd16(HDA_REG_CORBRP) & 0x8000U) && GetTickCount() - t0 < 5ULL) Pause();    // some never show it
    hda_wr16(HDA_REG_CORBRP, 0);
    t0 = GetTickCount();
    // [비트] 비트 15가 0으로 돌아올 때까지 기다린다
    while ((hda_rd16(HDA_REG_CORBRP) & 0x8000U) && GetTickCount() - t0 < 5ULL) Pause();
    hda_wr32(HDA_REG_RIRBLBASE, (DWORD)(QWORD)gs_hdaRirb);
    // [비트] 주소의 위 32비트
    hda_wr32(HDA_REG_RIRBLBASE + 4, (DWORD)((QWORD)gs_hdaRirb >> 32));
    hda_wr8(HDA_REG_RIRBSIZE, 0x02);
    hda_wr16(HDA_REG_RIRBWP, 0x8000U);
    hda_wr16(HDA_REG_RINTCNT, 1);
    hda_wr8(HDA_REG_RIRBCTL, 0x03);     // run, and note every answer in the status (interrupts are off in INTCTL)
    hda_wr8(HDA_REG_CORBCTL, 0x02);
    gs_hdaRirbRp = 0;
    return TRUE;
}

/**
 *  명령 고리로 명령 하나 보내고 답 받기
 *
 *  입력   : cmd (DWORD) - 명령
 *  출력   : outResp (DWORD*) - 답 (NULL이면 넣지 않는다)
 *  반환   : BOOL - 답이 왔으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_send_verb() → hda_ring_verb()
 *  호출하는 곳 : hda_send_verb()
 *  호출하는 함수 : hda_rd16(), hda_wr16(), GetTickCount(), hda_wr8(), Pause
 */
static BOOL hda_ring_verb(DWORD cmd, DWORD* outResp)
{
    // [비트] 256칸을 돌아가며 쓴다
    WORD wp = (WORD)((hda_rd16(HDA_REG_CORBWP) + 1U) & 0xFFU);
    gs_hdaCorb[wp] = cmd;
    __asm__ __volatile__("mfence" ::: "memory");
    hda_wr16(HDA_REG_CORBWP, wp);
    QWORD t0 = GetTickCount();
    while (GetTickCount() - t0 < 20ULL)
    {
        // [비트] 비트 7~0 = 컨트롤러가 마지막으로 쓴 답의 위치
        WORD rwp = (WORD)(hda_rd16(HDA_REG_RIRBWP) & 0xFFU);
        while (gs_hdaRirbRp != rwp)
        {
            // [비트] 256칸을 돌아가며 읽는다
            gs_hdaRirbRp = (WORD)((gs_hdaRirbRp + 1U) & 0xFFU);
            QWORD v = gs_hdaRirb[gs_hdaRirbRp];
            hda_wr8(HDA_REG_RIRBSTS, 0x05);
            // [비트] 비트 36 = 묻지 않았는데 코덱이 스스로 보낸 알림
            if ((v >> 32) & 0x10U) continue;        // the codec speaks by itself
            if (outResp) *outResp = (DWORD)v;
            return TRUE;
        }
        Pause();
    }
    return FALSE;
}

/**
 *  코덱에 명령 하나 보내고 답 받기
 *
 *  입력   : codec (int) - 코덱 번호
 *           nid (int) - 코덱 안의 노드 번호
 *           verb (DWORD) - 명령 (4비트 또는 12비트)
 *           param (DWORD) - 값 (16비트 또는 8비트)
 *  출력   : outResp (DWORD*) - 답 (NULL이면 넣지 않는다)
 *  반환   : BOOL - 답이 왔으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_send_verb()
 *  호출하는 곳 : hda_get(), hda_open_path(), hda_setup_codec(), hda_probe()
 *  호출하는 함수 : hda_ring_verb(), hda_rd16(), Pause, hda_wr16(), hda_wr32(), hda_rd32()
 */
static BOOL hda_send_verb(int codec, int nid, DWORD verb, DWORD param, DWORD* outResp)
{
    DWORD cmd;
    // [비트] 위쪽 비트가 있으면 12비트 명령이다
    if (verb & 0xF00)
        // [비트] 비트 31~28 = 코덱, 비트 27~20 = 노드
        cmd = ((DWORD)(codec & 0xF) << 28) | ((DWORD)(nid & 0xFF) << 20) |
              // [비트] 비트 19~8 = 12비트 명령, 비트 7~0 = 값
              ((verb & 0xFFF) << 8) | (param & 0xFF);
    else
        // [비트] 비트 31~28 = 코덱, 비트 27~20 = 노드
        cmd = ((DWORD)(codec & 0xF) << 28) | ((DWORD)(nid & 0xFF) << 20) |
              // [비트] 비트 19~16 = 4비트 명령, 비트 15~0 = 값
              ((verb & 0xF) << 16) | (param & 0xFFFF);
    if (gs_hdaUseRings)
        return hda_ring_verb(cmd, outResp);

    int spin;
    for (spin = 0; spin < 20000; spin++)
    {
        // [비트] 비트 0 = 앞의 명령을 처리 중
        if ((hda_rd16(HDA_REG_ICS) & 1U) == 0)
            break;
        Pause();
    }
    // [비트] 비트 0 = 아직도 처리 중
    if (hda_rd16(HDA_REG_ICS) & 1U)
        return FALSE;

    hda_wr16(HDA_REG_ICS, 2U); // Clear IRV (RW1C)
    hda_wr32(HDA_REG_ICW, cmd);
    hda_wr16(HDA_REG_ICS, 1U); // Set ICB to issue command

    for (spin = 0; spin < 20000; spin++)
    {
        WORD ics = hda_rd16(HDA_REG_ICS);
        // [비트] 비트 0이 0이고 비트 1이 1이면 답이 왔다
        if ((ics & 1U) == 0 && (ics & 2U) != 0)
        {
            DWORD resp = hda_rd32(HDA_REG_IRR);
            hda_wr16(HDA_REG_ICS, 2U);
            if (outResp) *outResp = resp;
            return TRUE;
        }
        Pause();
    }
    return FALSE;
}

/**
 *  코덱의 값 읽기
 *
 *  입력   : codec (int) - 코덱 번호
 *           nid (int) - 코덱 안의 노드 번호
 *           verb (DWORD) - 명령
 *           param (DWORD) - 값
 *  반환   : DWORD - 답, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_setup_codec() → hda_get()
 *  호출하는 곳 : hda_amp_gain(), hda_connection(), hda_open_path(), hda_setup_codec()
 *  호출하는 함수 : hda_send_verb()
 */
static DWORD hda_get(int codec, int nid, DWORD verb, DWORD param)
{
    DWORD v = 0;
    return hda_send_verb(codec, nid, verb, param, &v) ? v : 0;
}

/**
 *  증폭기에서 소리를 키우지도 줄이지도 않는 단계 (0dB)
 *
 *  기능   : 0 dB, or the loudest step when the amplifier has no 0 dB
 *  입력   : codec (int) - 코덱 번호
 *           fg (int) - 소리 기능 묶음의 노드 번호
 *           nid (int) - 코덱 안의 노드 번호
 *           wcap (DWORD) - 노드의 능력
 *           input (BOOL) - TRUE면 입력 쪽 증폭기
 *  반환   : DWORD - 단계. 0dB이 없으면 가장 큰 단계
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_setup_codec() → hda_amp_gain()
 *  호출하는 곳 : hda_open_path(), hda_setup_codec()
 *  호출하는 함수 : hda_get()
 */
static DWORD hda_amp_gain(int codec, int fg, int nid, DWORD wcap, BOOL input)
{
    DWORD param = input ? 0x0D : 0x12;
    // [비트] 비트 3 = 노드가 자기만의 증폭기 정보를 가지고 있다
    DWORD caps = hda_get(codec, (wcap & 8U) ? nid : fg, HDA_VERB_GET_PARAM, param);
    // [비트] 비트 6~0 = 0dB의 단계, 비트 14~8 = 단계 수
    DWORD offset = caps & 0x7FU, steps = (caps >> 8) & 0x7FU;
    return offset && offset <= steps ? offset : steps;
}

/**
 *  노드에 이어진 다른 노드 찾기
 *
 *  기능   : Connection number i of a widget, -1 = there is none
 *  입력   : codec (int) - 코덱 번호
 *           nid (int) - 코덱 안의 노드 번호
 *           index (int) - 몇 번째 연결인가
 *  출력   : count (int*) - 연결 수 (NULL이면 넣지 않는다)
 *  반환   : int - 노드 번호, 없으면 -1
 *  콜스택 : 부트로더 → START → Main() → … → HDA_InstallDevice() → hda_probe() → hda_setup_codec() → hda_open_path() → hda_connection()
 *  호출하는 곳 : hda_open_path()
 *  호출하는 함수 : hda_get()
 */
static int hda_connection(int codec, int nid, int index, int* count)
{
    DWORD len = hda_get(codec, nid, HDA_VERB_GET_PARAM, 0x0E);
    // [비트] 비트 6~0 = 목록의 칸 수
    int entries = (int)(len & 0x7FU), n = 0, prev = 0;
    // [비트] 비트 7 = 한 칸이 16비트인가 (0이면 8비트)
    BOOL longForm = (len & 0x80U) != 0;
    int per = longForm ? 2 : 4, bits = longForm ? 16 : 8;
    DWORD word = 0;
    for (int e = 0; e < entries; e++)
    {
        if (e % per == 0) word = hda_get(codec, nid, 0xF02, (DWORD)e);
        // [비트] 32비트에 든 여러 칸 중에서 하나를 꺼낸다
        DWORD v = (word >> ((e % per) * bits)) & (longForm ? 0xFFFFU : 0xFFU);
        // [비트] 가장 위 비트 = "앞 번호부터 여기까지"라는 범위
        BOOL range = (v >> (bits - 1)) & 1U;
        // [비트] 나머지 비트 = 노드 번호
        int id = (int)(v & (longForm ? 0x7FFFU : 0x7FU));
        for (int k = (range && e > 0 && id > prev) ? prev + 1 : id; k <= id; k++)
        {
            if (n == index) { if (!count) return k; index = -2 - k; }
            n++;
        }
        prev = id;
    }
    if (count) *count = n;
    return index <= -2 ? -2 - index : -1;
}

/**
 *  단자에서 변환기(DAC)까지 소리 길 열기 (거꾸로 따라간다)
 *
 *  기능   : Opens the way from a widget back to a converter. Returns the converter
 *  입력   : codec (int) - 코덱 번호
 *           fg (int) - 소리 기능 묶음의 노드 번호
 *           nid (int) - 코덱 안의 노드 번호
 *           depth (int) - 지금까지 거친 노드 수
 *  반환   : int - 변환기의 노드 번호, 길이 없으면 -1
 *  콜스택 : 부트로더 → START → Main() → … → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_setup_codec() → hda_open_path()
 *  호출하는 곳 : hda_setup_codec()
 *  호출하는 함수 : hda_get(), hda_connection(), hda_send_verb(), hda_amp_gain()
 */
static int hda_open_path(int codec, int fg, int nid, int depth)
{
    DWORD wcap = hda_get(codec, nid, HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP);
    // [비트] 비트 23~20 = 노드 종류 (0 = 변환기, 2 = 섞기, 3 = 고르기, 4 = 단자)
    int type = (int)((wcap >> 20) & 0x0FU), count = 0;
    if (type == 0) return nid;
    if (depth > 5 || (depth > 0 && type != 2 && type != 3)) return -1;
    hda_connection(codec, nid, 0, &count);
    for (int i = 0; i < count && i < 16; i++)
    {
        int from = hda_connection(codec, nid, i, NULL);
        int dac = from > 0 ? hda_open_path(codec, fg, from, depth + 1) : -1;
        if (dac < 0) continue;
        if (type != 2 && count > 1) hda_send_verb(codec, nid, 0x701, (DWORD)i, NULL);
        // [비트] 비트 1 = 입력 쪽 증폭기가 있다
        if (wcap & 2U)      // input amplifier: open this input, on a pin it belongs to recording
            // [비트] 비트 14 = 입력, 13~12 = 왼쪽과 오른쪽, 11~8 = 몇 번째 입력, 7 = 음소거, 6~0 = 단계
            if (type != 4) hda_send_verb(codec, nid, 0x3, 0x7000U | ((DWORD)i << 8) | hda_amp_gain(codec, fg, nid, wcap, TRUE), NULL);
        // [비트] 비트 2 = 출력 쪽 증폭기가 있다
        if (wcap & 4U)
            // [비트] 비트 15 = 출력, 13~12 = 왼쪽과 오른쪽
            hda_send_verb(codec, nid, 0x3, 0xB000U | hda_amp_gain(codec, fg, nid, wcap, FALSE), NULL);
        return dac;
    }
    return -1;
}

/**
 *  코덱의 노드를 켜고, 소리를 낼 단자를 고르고, 점수 매기기
 *
 *  기능   : 점수: 이어폰이 꽂힌 단자가 가장 높고, 그다음이 스피커, 그 밖의 단자 순서다
 *  입력   : codec (int) - 코덱 번호
 *  출력   : out (HDA_OUTPUT*) - 출력 정보. 소리를 낼 수 없으면 mmio가 NULL로 남는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe() → hda_setup_codec()
 *  호출하는 곳 : hda_probe()
 *  호출하는 함수 : hda_send_verb(), hda_amp_gain(), hda_get(), hda_open_path(), DebugLog_Write(), sprintf()
 */
static void hda_setup_codec(int codec, HDA_OUTPUT* out)
{
    DWORD vendor = 0, sub = 0;
    if (!hda_send_verb(codec, 0, HDA_VERB_GET_PARAM, HDA_PARAM_VENDOR_ID, &vendor) || vendor == 0 || vendor == 0xFFFFFFFFU)
        return;
    if (!hda_send_verb(codec, 0, HDA_VERB_GET_PARAM, HDA_PARAM_NODE_COUNT, &sub))
        return;

    // [비트] 비트 23~16 = 첫 노드 번호
    int fgStart = (int)((sub >> 16) & 0xFF);
    // [비트] 비트 7~0 = 노드 수
    int fgCount = (int)(sub & 0xFF);
    int fg;
    for (fg = fgStart; fg < fgStart + fgCount; fg++)
    {
        DWORD fgType = 0;
        if (!hda_send_verb(codec, fg, HDA_VERB_GET_PARAM, HDA_PARAM_FUNC_GROUP_TYPE, &fgType))
            continue;
        // [비트] 1 = 소리 기능 묶음
        if ((fgType & 0xFF) != 0x01) // 0x01 = Audio Function Group
            continue;

        // Power up AFG to D0
        hda_send_verb(codec, fg, HDA_VERB_SET_POWER_STATE, 0x00, NULL);

        DWORD wNodes = 0;
        if (!hda_send_verb(codec, fg, HDA_VERB_GET_PARAM, HDA_PARAM_NODE_COUNT, &wNodes))
            continue;
        // [비트] 비트 23~16 = 첫 노드 번호
        int wStart = (int)((wNodes >> 16) & 0xFF);
        // [비트] 비트 7~0 = 노드 수
        int wCount = (int)(wNodes & 0xFF);
        int dacNid = -1, pinNid = -1;
        int score = 0;
        BOOL allDigital = TRUE;
        int n;
        for (n = wStart; n < wStart + wCount; n++)
        {
            DWORD wcap = 0;
            if (!hda_send_verb(codec, n, HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP, &wcap))
                continue;
            // [비트] 비트 23~20 = 노드 종류
            int wtype = (int)((wcap >> 20) & 0x0F);
            // [비트] 비트 9 = 디지털(HDMI, 광출력)
            BOOL isDigital = ((wcap & (1U << 9)) != 0);
            if (wtype == 0) // Audio Output (DAC / HDMI Digital Converter)
            {
                hda_send_verb(codec, n, HDA_VERB_SET_POWER_STATE, 0x00, NULL);
                hda_send_verb(codec, n, 0x2, HDA_FMT_48K_16_ST, NULL);
                // [비트] 비트 7~4 = 스트림 번호, 비트 3~0 = 첫 채널
                hda_send_verb(codec, n, HDA_VERB_SET_CHANNEL_STREAM, (HDA_STREAM_TAG << 4) | 0, NULL);
                // [비트] 출력 증폭기의 음소거를 풀고 0dB로 맞춘다
                hda_send_verb(codec, n, 0x3, 0xB000U | hda_amp_gain(codec, fg, n, wcap, FALSE), NULL); // Unmute output amp L+R
                if (!isDigital) allDigital = FALSE;
                // [비트] 위 16비트 = 제조사 번호 (0x1002 = AMD)
                if (isDigital || (vendor >> 16) == 0x1002U)
                {
                    /* Enable digital audio output (HDMI/DP) for AMD 1002:AA01 and similar codecs */
                    hda_send_verb(codec, n, 0x70D, 0x01, NULL); // SET_DIGI_CONVERT_1: DIGEN=1
                    hda_send_verb(codec, n, 0x72D, 0x01, NULL); // SET_CVT_CHAN_COUNT: 2 channels (N-1=1)
                }
                if (dacNid < 0) dacNid = n;
            }
            else if (wtype == 4) // Pin Complex
            {
                hda_send_verb(codec, n, HDA_VERB_SET_POWER_STATE, 0x00, NULL);
                // [비트] 비트 6 = 출력 켜기, 비트 7 = 이어폰용 증폭기 켜기
                hda_send_verb(codec, n, HDA_VERB_SET_PIN_CTL, (isDigital || (vendor >> 16) == 0x1002U) ? 0x40 : 0xC0, NULL);
                hda_send_verb(codec, n, HDA_VERB_SET_EAPD, 0x02, NULL);    // EAPD enable (laptop speakers!)
                hda_send_verb(codec, n, 0x3, 0xB07F, NULL);                // Unmute pin output amp
                // [비트] 위 16비트 = 제조사 번호 (0x1002 = AMD)
                if (isDigital || (vendor >> 16) == 0x1002U)
                {
                    /* Enable continuous HDMI/DP Audio InfoFrame transmission */
                    hda_send_verb(codec, n, 0x732, 0xC0, NULL); // SET_HDMI_DIP_XMIT_CTRL
                }
                if (pinNid < 0) pinNid = n;
            }
            else if (wtype == 2 || wtype == 3) // Mixer / Selector
            {
                hda_send_verb(codec, n, HDA_VERB_SET_POWER_STATE, 0x00, NULL);
                hda_send_verb(codec, n, 0x3, 0xB07F, NULL);
                hda_send_verb(codec, n, 0x3, 0x707F, NULL);
            }
        }

        if (dacNid >= 0)
        {
            // The jacks: what each is for, whether something is plugged in, and the way to its converter
            static const char* const kinds[16] = { "line-out", "speaker", "headphone", "cd", "spdif", "digital", "modem", "modem",
                                                   "line-in", "aux", "mic", "phone", "spdif-in", "digital-in", "?", "other" };
            for (n = wStart; n < wStart + wCount; n++)
            {
                DWORD wcap = hda_get(codec, n, HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP);
                // [비트] 비트 23~20이 4가 아니면 단자가 아니다
                if (((wcap >> 20) & 0x0FU) != 4) continue;
                DWORD config = hda_get(codec, n, 0xF1C, 0), pcap = hda_get(codec, n, HDA_VERB_GET_PARAM, 0x0C);
                // [비트] 비트 23~20 = 단자의 쓰임 (0 = 라인 출력, 1 = 스피커, 2 = 이어폰, 4·5 = 디지털)
                int kind = (int)((config >> 20) & 0x0FU), way = -1;
                // [비트] 비트 31~30이 1이면 아무것도 연결되지 않은 단자다
                BOOL used = (config >> 30) != 1U;       // 1 = nothing is connected to this pin
                // [비트] 비트 2 = 꽂힘을 알 수 있다. 비트 8이 1이면 알 수 없다고 제조사가 적어 둔 것이다
                BOOL detect = (pcap & 4U) && !((config >> 8) & 1U);
                // [비트] 비트 31 = 꽂혀 있다
                BOOL plugged = detect && (hda_get(codec, n, 0xF09, 0) >> 31);
                // [비트] 비트 4 = 소리를 낼 수 있는 단자
                if (used && (pcap & 0x10U) && (kind <= 2 || kind == 4 || kind == 5))
                {
                    way = hda_open_path(codec, fg, n, 0);
                    int value = 0;
                    // [비트] 비트 9가 0이면 아날로그다
                    if (!(wcap & (1U << 9)) && kind <= 2 && way >= 0)
                        value = plugged ? 40 : kind == 1 ? 30 : 20;
                    else if (plugged) value = 10;       // a monitor
                    else value = 1;
                    if (value > score) { score = value; pinNid = n; if (way >= 0) dacNid = way; }
                }
                if (used)
                    DebugLog_Write("HDA", "codec %d pin 0x%02X %s config=0x%08X caps=0x%08X plugged=%s DAC=%d", codec, (DWORD)n,
                                   kinds[kind], config, pcap, detect ? (plugged ? "yes" : "no") : "?", way);
            }
            out->mmio      = gs_hdaMmio;
            out->streamOff = gs_hdaOutStreamOff;
            out->codec     = codec;
            out->dac       = dacNid;
            out->pin       = pinNid;
            out->vendor    = vendor;
            out->digital   = allDigital;
            out->score     = score;
            sprintf(out->info, "Intel HDA Codec 0x%08X (DAC=%d Pin=%d)", vendor, dacNid, pinNid);
            return;
        }
    }
}

/**
 *  출력 스트림을 처음 상태로 만들고 고리의 주소와 형식 적기
 *
 *  기능   : The ring in memory is the same for all outputs, only one of them plays it
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → Apply() → HDA_SelectOutput() → hda_choose() → hda_activate() → hda_prepare_stream()
 *  호출하는 곳 : hda_activate()
 *  호출하는 함수 : hda_wr8(), GetTickCount(), hda_rd8(), Pause, hda_wr32(), hda_wr16()
 */
static void hda_prepare_stream(void)
{
    DWORD sd = gs_hdaOutStreamOff;
    hda_wr8(sd + HDA_SD_CTL, 0x00);     // it has to stand still before the reset
    QWORD t0 = GetTickCount();
    // [비트] 비트 1(실행)이 꺼질 때까지 기다린다
    while ((hda_rd8(sd + HDA_SD_CTL) & 0x02) != 0 && (GetTickCount() - t0) < 100ULL) Pause();
    hda_wr8(sd + HDA_SD_CTL, 0x01); // SRST=1
    t0 = GetTickCount();
    // [비트] 비트 0(초기화)이 켜질 때까지 기다린다
    while ((hda_rd8(sd + HDA_SD_CTL) & 0x01) == 0 && (GetTickCount() - t0) < 100ULL) Pause();
    hda_wr8(sd + HDA_SD_CTL, 0x00); // SRST=0
    t0 = GetTickCount();
    // [비트] 비트 0이 꺼질 때까지 기다린다
    while ((hda_rd8(sd + HDA_SD_CTL) & 0x01) != 0 && (GetTickCount() - t0) < 100ULL) Pause();

    hda_wr8(sd + HDA_SD_STS, 0x1C); // Clear status bits
    hda_wr32(sd + HDA_SD_CBL, HDA_BUF_BYTES * HDA_BDL_COUNT);
    hda_wr16(sd + HDA_SD_LVI, HDA_BDL_COUNT - 1);
    hda_wr16(sd + HDA_SD_FMT, HDA_FMT_48K_16_ST);
    // [비트] 주소의 아래 32비트
    hda_wr32(sd + HDA_SD_BDPL, (DWORD)((QWORD)gs_hdaBDL & 0xFFFFFFFFULL));
    // [비트] 주소의 위 32비트
    hda_wr32(sd + HDA_SD_BDPU, (DWORD)((QWORD)gs_hdaBDL >> 32));
    // Set stream tag = 1 (bits 23:20 -> byte at offset +2 bits 7:4)
    // [비트] 위 4비트 = 스트림 번호
    hda_wr8(sd + HDA_SD_CTL + 2, (BYTE)(HDA_STREAM_TAG << 4));
}

/**
 *  쓸 출력 바꾸기
 *
 *  입력   : index (int) - 출력 번호 (0부터)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → UserSettings_Load() → Apply() → HDA_SelectOutput() → hda_choose() → hda_activate()
 *  호출하는 곳 : hda_choose()
 *  호출하는 함수 : Lock(), hda_wr8(), hda_clear_rings(), hda_prepare_stream(), memcpy(), Unlock(), DebugLog_Write()
 */
static void hda_activate(int index)
{
    if (index < 0 || index >= gs_hdaOutCount || index == gs_hdaActive) return;
    const HDA_OUTPUT* out = &gs_hdaOut[index];
    Lock(&gs_hdaMutex);
    if (gs_hdaActive >= 0)
        hda_wr8(gs_hdaOutStreamOff + HDA_SD_CTL, 0x00);
    gs_hdaMmio         = out->mmio;
    gs_hdaOutStreamOff = out->streamOff;
    hda_clear_rings();
    for (int i = 0; i < HDA_MAX_SOURCES; i++) gs_hdaSrc[i].active = FALSE;
    gs_hdaPlayed = 0;
    gs_hdaStreaming = FALSE;
    hda_prepare_stream();
    memcpy(gs_hdaInfo, out->info, sizeof(gs_hdaInfo));
    gs_hdaActive = index;
    gs_hdaReady = TRUE;
    Unlock(&gs_hdaMutex);
    DebugLog_Write("HDA", "READY info='%s' mmio=0x%Q outSD=0x%X output=%d/%d", gs_hdaInfo, (QWORD)gs_hdaMmio, gs_hdaOutStreamOff,
                   index + 1, gs_hdaOutCount);
}

/**
 *  점수나 설정에 따라 출력 고르기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → Apply() → HDA_SelectOutput() → hda_choose()
 *  호출하는 곳 : HDA_SelectOutput(), HDA_InstallDevice()
 *  호출하는 함수 : hda_activate()
 */
static void hda_choose(void)
{
    int best = 0;
    if (gs_hdaOutCount == 0) return;
    for (int i = 1; i < gs_hdaOutCount; i++)
        if (gs_hdaOut[i].score > gs_hdaOut[best].score) best = i;
    if (gs_hdaWanted > 0 && gs_hdaWanted <= gs_hdaOutCount) best = gs_hdaWanted - 1;
    hda_activate(best);
}

/**
 *  설정에서 출력 고르기
 *
 *  입력   : number (int) - 0 = 자동, 1부터 = 출력 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → UserSettings_Load() → Apply() → HDA_SelectOutput()
 *  호출하는 곳 : Click(), Apply()
 *  호출하는 함수 : hda_choose()
 */
void HDA_SelectOutput(int number)
{
    gs_hdaWanted = number;
    hda_choose();
}

/**
 *  찾은 출력 수
 *
 *  입력   : 없음
 *  반환   : int - 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → HDA_GetOutputCount()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → HDA_GetOutputCount()
 *  호출하는 곳 : DrawSettingsUI()
 */
int HDA_GetOutputCount(void)  { return gs_hdaOutCount; }
/**
 *  지금 쓰는 출력
 *
 *  입력   : 없음
 *  반환   : int - 번호 (1부터), 없으면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → HDA_GetActiveOutput()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → HDA_GetActiveOutput()
 *  호출하는 곳 : DrawSettingsUI()
 */
int HDA_GetActiveOutput(void) { return gs_hdaActive + 1; }

/**
 *  설정 창에 보일 출력의 이름 만들기
 *
 *  기능   : Name for the settings, UTF-8
 *  입력   : number (int) - 출력 번호 (1부터)
 *  출력   : text (char*) - 이름 (UTF-8, 64바이트 이상)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → HDA_GetOutputName()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → HDA_GetOutputName()
 *  호출하는 곳 : DrawSettingsUI()
 *  호출하는 함수 : sprintf()
 */
void HDA_GetOutputName(int number, char* text)
{
    text[0] = 0;
    if (number < 1 || number > gs_hdaOutCount) return;
    const HDA_OUTPUT* out = &gs_hdaOut[number - 1];
    // [비트] 위 16비트 = 제조사 번호
    DWORD v = out->vendor >> 16;
    const char* maker = v == 0x10ECU ? "Realtek" : v == 0x1002U ? "AMD" : v == 0x10DEU ? "NVIDIA" : v == 0x8086U ? "Intel" :
                        v == 0x14F1U ? "Conexant" : v == 0x111DU ? "IDT" : v == 0x1013U ? "Cirrus" : "HDA";
    sprintf(text, "%s (%s)", out->digital ? "모니터 HDMI/DP" : "스피커, 이어폰 단자", maker);
}

/**
 *  소리 고리와 그 목록(BDL)의 메모리 얻기
 *
 *  입력   : 없음
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_allocate()
 *  호출하는 곳 : HDA_InstallDevice()
 *  호출하는 함수 : AllocateMemory(), memset(), InitializeMutex()
 */
static BOOL hda_allocate(void)
{
    if (gs_hdaRing) return TRUE;
    // Allocate 128-byte aligned BDL + contiguous 256KB DMA ring buffer (16 * 16KB)
    void* rawBDL = AllocateMemory(256 + sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);
    if (!rawBDL)
        return FALSE;
    // [비트] 128의 배수로 올린다 (컨트롤러가 요구한다)
    gs_hdaBDL = (HDA_BDL_ENTRY*)(((QWORD)rawBDL + 127ULL) & ~127ULL);
    memset(gs_hdaBDL, 0, sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);

    void* rawRing = AllocateMemory(HDA_RING_BYTES + 256);
    if (!rawRing)
        return FALSE;
    // [비트] 128의 배수로 올린다
    gs_hdaRing = (BYTE*)(((QWORD)rawRing + 127ULL) & ~127ULL);
    memset(gs_hdaRing, 0, HDA_RING_BYTES);

    for (int i = 0; i < HDA_BDL_COUNT; i++)
    {
        gs_hdaBDL[i].addr = (QWORD)(gs_hdaRing + (QWORD)i * HDA_BUF_BYTES);
        gs_hdaBDL[i].len  = HDA_BUF_BYTES;
        gs_hdaBDL[i].ioc  = 0;
    }
    InitializeMutex(&gs_hdaMutex);
    return TRUE;
}

/**
 *  컨트롤러가 CPU 캐시에 있는 최신 데이터를 읽게 설정하기 (제조사마다 다르다)
 *
 *  기능   : The controller must see what the processor has written to its cache
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_pci_setup()
 *  호출하는 곳 : HDA_InstallDevice()
 *  호출하는 함수 : pci_configWrite_byte(), pci_configRead(), pci_configWrite_word()
 */
static void hda_pci_setup(pciDev_t* pciDev)
{
    if (pciDev->vendorID == 0x8086U)
    {
        // [비트] 비트 2~0 = 0으로 한다 (메모리 요청의 종류)
        pci_configWrite_byte(pciDev, 0x44, (uint8_t)(pci_configRead(pciDev, 0x44, 1) & 0xF8U));             // traffic class 0
        // [비트] 비트 11을 끄면 캐시를 확인한다
        pci_configWrite_word(pciDev, 0x78, (uint16_t)(pci_configRead(pciDev, 0x78, 2) & ~0x0800U));         // snooping on
    }
    else if (pciDev->vendorID == 0x1002U || pciDev->vendorID == 0x1022U)
        // [비트] 비트 2~0 = 010: 캐시를 확인한다 (AMD)
        pci_configWrite_byte(pciDev, 0x42, (uint8_t)((pci_configRead(pciDev, 0x42, 1) & 0xF8U) | 0x02U));
    else if (pciDev->vendorID == 0x10DEU)
        // [비트] 아래 4비트를 켠다: 캐시를 확인한다 (NVIDIA)
        pci_configWrite_byte(pciDev, 0x4E, (uint8_t)(pci_configRead(pciDev, 0x4E, 1) | 0x0FU));
}

/**
 *  컨트롤러를 다시 시작하고 연결된 코덱을 모두 찾기
 *
 *  기능   : Fills gs_hdaOut with the codecs of the controller in gs_hdaMmio
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *           mmioBase (QWORD) - 레지스터의 주소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice() → hda_probe()
 *  호출하는 곳 : HDA_InstallDevice()
 *  호출하는 함수 : hda_wr32(), GetTickCount(), hda_rd32(), Pause, Sleep(), DebugLog_Write(), hda_rd16(), hda_send_verb(), hda_start_rings(), hda_setup_codec() 외 2개
 */
static void hda_probe(pciDev_t* pciDev, QWORD mmioBase)
{
    // Controller Reset: CRST=0 -> wait -> CRST=1 -> wait
    hda_wr32(HDA_REG_GCTL, 0);
    QWORD t0 = GetTickCount();
    // [비트] 비트 0이 0이 될 때까지 기다린다 (멈춤)
    while ((hda_rd32(HDA_REG_GCTL) & 1U) != 0)
    {
        if (GetTickCount() - t0 > 500ULL) break;
        Pause();
    }
    Sleep(1);
    hda_wr32(HDA_REG_GCTL, 1U);
    t0 = GetTickCount();
    // [비트] 비트 0이 1이 될 때까지 기다린다 (다시 동작)
    while ((hda_rd32(HDA_REG_GCTL) & 1U) == 0)
    {
        if (GetTickCount() - t0 > 500ULL)
        {
            DebugLog_Write("HDA", "%04X:%04X does not leave the reset", (DWORD)pciDev->vendorID, (DWORD)pciDev->deviceID);
            return;
        }
        Pause();
    }

    // Wait briefly for codecs to report in STATESTS
    Sleep(5);
    t0 = GetTickCount();
    while (hda_rd16(HDA_REG_STATESTS) == 0 && GetTickCount() - t0 < 50ULL) Sleep(1);
    WORD gcap = hda_rd16(HDA_REG_GCAP);
    // [비트] 비트 11~8 = 입력 스트림 수
    int iss = (int)((gcap >> 8) & 0x0F);  // Number of Input Streams
    // [비트] 비트 15~12 = 출력 스트림 수
    int oss = (int)((gcap >> 12) & 0x0F); // Number of Output Streams
    WORD statests = hda_rd16(HDA_REG_STATESTS);
    DebugLog_Write("HDA", "controller %04X:%04X at %d:%d.%d mmio=0x%Q gcap=0x%04X codecs=0x%04X", (DWORD)pciDev->vendorID,
                   (DWORD)pciDev->deviceID, (int)pciDev->bus, (int)pciDev->device, (int)pciDev->func, mmioBase, (DWORD)gcap, (DWORD)statests);
    if (oss == 0)
        return;
    gs_hdaOutStreamOff = (DWORD)(0x80 + iss * 0x20);

    if (statests == 0) statests = 1;    // Try codec 0 even if STATESTS wasn't latched
    for (int codec = 0; codec < 15 && gs_hdaOutCount < HDA_MAX_OUTPUTS; codec++)
    {
        DWORD id = 0;
        // [비트] 비트 번호 = 코덱 번호. 1이면 연결되어 있다
        if (!(statests & (1U << codec))) continue;
        if (!hda_send_verb(codec, 0, HDA_VERB_GET_PARAM, HDA_PARAM_VENDOR_ID, &id) && !gs_hdaUseRings && hda_start_rings())
        {
            gs_hdaUseRings = TRUE;
            hda_send_verb(codec, 0, HDA_VERB_GET_PARAM, HDA_PARAM_VENDOR_ID, &id);
        }
        HDA_OUTPUT* out = &gs_hdaOut[gs_hdaOutCount];
        out->mmio = NULL;
        hda_setup_codec(codec, out);
        DebugLog_Write("HDA", "codec %d vendor=0x%08X %s score=%d commands=%s", codec, id, out->mmio ? out->info : "no output",
                       out->mmio ? out->score : 0, gs_hdaUseRings ? "ring" : "immediate");
        if (out->mmio) gs_hdaOutCount++;
    }
    if (gs_hdaUseRings)     // the rings are used again for the next controller
    {
        hda_wr8(HDA_REG_CORBCTL, 0);
        hda_wr8(HDA_REG_RIRBCTL, 0);
        t0 = GetTickCount();
        // [비트] 비트 1(실행)이 꺼질 때까지 기다린다
        while (((hda_rd8(HDA_REG_CORBCTL) | hda_rd8(HDA_REG_RIRBCTL)) & 2U) && GetTickCount() - t0 < 50ULL) Pause();
        gs_hdaUseRings = FALSE;
    }
}

/**
 *  PCI에서 찾은 HDA 컨트롤러 초기화 (컨트롤러마다 부른다)
 *
 *  기능   : Called for every controller. Returns TRUE when it can play
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *  반환   : BOOL - 소리를 낼 수 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda() → HDA_InstallDevice()
 *  호출하는 곳 : dm_start_hda()
 *  호출하는 함수 : pci_configRead(), DebugLog_Write(), hda_allocate(), pci_configWrite_word(), hda_pci_setup(), pci_mapMMIO(), Lock(), hda_probe(), Unlock(), hda_choose(), printf()
 */
BOOL HDA_InstallDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_hdaOutCount >= HDA_MAX_OUTPUTS)
        return FALSE;

    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    // [비트] 비트 0이 1이면 I/O 포트라 쓸 수 없다
    if (bar0 & 1U)
        return FALSE;
    // [비트] 아래 4비트는 표시라 지운다
    QWORD mmioBase = (QWORD)(bar0 & ~0xFULL);
    // [비트] 비트 2~1이 2면 64비트 주소다
    if (((bar0 >> 1) & 3U) == 2U)
        // [비트] 주소의 위 32비트를 더한다
        mmioBase |= ((QWORD)bar1 << 32);
    if (mmioBase == 0)
    {
        DebugLog_Write("HDA", "%04X:%04X has no address", (DWORD)pciDev->vendorID, (DWORD)pciDev->deviceID);
        return FALSE;
    }
    for (int i = 0; i < gs_hdaOutCount; i++)
        if (gs_hdaOut[i].mmio == (volatile BYTE*)mmioBase) return FALSE;    // it is already in use
    if (!hda_allocate())
        return FALSE;

    WORD cmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    // [비트] 비트 1 = 메모리 접근, 비트 2 = DMA
    cmd |= 0x0006; // Memory Space + Bus Master
    pci_configWrite_word(pciDev, PCI_COMMAND, cmd);
    hda_pci_setup(pciDev);
    pci_mapMMIO((uintptr_t)mmioBase, 0x10000);

    int before = gs_hdaOutCount;
    Lock(&gs_hdaMutex);
    volatile BYTE* oldMmio = gs_hdaMmio;
    DWORD oldStream = gs_hdaOutStreamOff;
    gs_hdaMmio = (volatile BYTE*)mmioBase;
    hda_probe(pciDev, mmioBase);
    gs_hdaMmio = oldMmio;
    gs_hdaOutStreamOff = oldStream;
    Unlock(&gs_hdaMutex);
    if (gs_hdaOutCount == before)
        return FALSE;
    hda_choose();
    printf("[HDA] %s ready (MMIO=0x%Q, OutSD=0x%X)\n", gs_hdaInfo, (QWORD)gs_hdaMmio, gs_hdaOutStreamOff);
    return TRUE;
}

/**
 *  소리를 낼 수 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DebugLog_Init() → HDA_IsAvailable()
 *           또는 Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → HDA_IsAvailable()
 *  호출하는 곳 : DebugLog_Init(), PlayPing(), DrawTaskbarContents(), PlayUnifiedTone(), DrawSettingsUI(), dsb_Play(), w32_waveOutGetNumDevs(), w32_waveOutOpen() 외 7곳
 */
BOOL HDA_IsAvailable(void)
{
    return gs_hdaReady || DriverAudio_IsAvailable();
}

/**
 *  지금 출력의 설명
 *
 *  입력   : 없음
 *  반환   : const char* - 글
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → HDA_GetCodecInfo()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → HDA_GetCodecInfo()
 *  호출하는 곳 : DrawSettingsUI(), wb_load_builtin_sysinfo()
 */
const char* HDA_GetCodecInfo(void)
{
    return DriverAudio_IsAvailable() ? DriverAudio_GetName() : gs_hdaInfo;
}

/**
 *  지금까지 넣은 표본 수
 *
 *  입력   : 없음
 *  반환   : DWORD - 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → HDA_GetFramesPlayed()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → HDA_GetFramesPlayed()
 *  호출하는 곳 : DrawSettingsUI()
 */
DWORD HDA_GetFramesPlayed(void)
{
    return DriverAudio_IsAvailable() ? DriverAudio_GetFrames() : gs_hdaFramesPlayed;
}

/**
 *  고리의 한 부분을 조용하게 만들기 (끝에 닿으면 처음으로 돌아간다)
 *
 *  입력   : ring (BYTE*) - 고리
 *           at (QWORD) - 시작 위치 (처음부터 센 바이트)
 *           countBytes (DWORD) - 바이트 수 (고리보다 작다)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → HDA_WatchdogTick() → hda_advance() → hda_zero_ring_span()
 *  호출하는 곳 : hda_advance()
 *  호출하는 함수 : memset()
 */
static void hda_zero_ring_span(BYTE* ring, QWORD at, DWORD countBytes)
{
    DWORD start = (DWORD)(at % HDA_RING_BYTES);
    DWORD first = HDA_RING_BYTES - start;
    if (first > countBytes) first = countBytes;
    memset(ring + start, 0, first);
    memset(ring, 0, countBytes - first);
}

/**
 *  카드가 읽은 만큼 앞으로 가기 (gs_hdaMutex를 잡고 부른다)
 *
 *  기능   : 이미 나간 소리를 모든 고리에서 지우고, 다 나간 프로그램의 자리를 비운다
 *           고리 한 바퀴(약 1.36초) 가까이 부르지 않았으면 얼마나 갔는지 알 수 없으므로 처음부터 다시 시작한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutWrite() → HDA_PlayPCM() → hda_advance()
 *           또는 부트로더 → START → Main() → StartWindowManager() → HDA_WatchdogTick() → hda_advance()
 *  호출하는 곳 : HDA_Stop(), HDA_WatchdogTick(), HDA_PlayPCM()
 *  호출하는 함수 : GetTickCount(), hda_rd8(), hda_rd32(), hda_clear_rings(), hda_zero_ring_span()
 */
static void hda_advance(void)
{
    DWORD sd = gs_hdaOutStreamOff;
    int i;
    BOOL any = FALSE;
    QWORD now = GetTickCount();
    // [비트] 비트 1 = 실행 중
    BOOL running = ((hda_rd8(sd + HDA_SD_CTL) & 0x02) != 0);
    // [비트] 4의 배수로 내린다 (표본 하나가 4바이트)
    DWORD lpib = running ? ((hda_rd32(sd + HDA_SD_LPIB) % HDA_RING_BYTES) & ~3U) : 0U;

    if (!running || !gs_hdaStreaming || now - gs_hdaPlayedMs > 1200ULL)
    {
        hda_clear_rings();
        for (i = 0; i < HDA_MAX_SOURCES; i++) gs_hdaSrc[i].active = FALSE;
        gs_hdaPlayed = lpib;
        gs_hdaPlayedMs = now;
        gs_hdaStreaming = FALSE;
        return;
    }
    DWORD moved = (lpib + HDA_RING_BYTES - (DWORD)(gs_hdaPlayed % HDA_RING_BYTES)) % HDA_RING_BYTES;
    gs_hdaPlayedMs = now;
    if (moved > HDA_RING_BYTES - 4096U) return;     // the position went back a little: not a whole round
    hda_zero_ring_span(gs_hdaRing, gs_hdaPlayed, moved);
    for (i = 0; i < HDA_MAX_SOURCES; i++)
    {
        HDA_SOURCE* src = &gs_hdaSrc[i];
        if (!src->active) continue;
        hda_zero_ring_span(src->ring, gs_hdaPlayed, moved);
        if (src->write <= gs_hdaPlayed + moved) src->active = FALSE;
        else any = TRUE;
    }
    gs_hdaPlayed += moved;
    if (!any) gs_hdaStreaming = FALSE;
    __asm__ __volatile__("sfence" ::: "memory");
}

/**
 *  모든 프로그램의 소리를 더해 카드가 읽는 고리에 쓰기 (gs_hdaMutex를 잡고 부른다)
 *
 *  입력   : at (QWORD) - 시작 위치 (처음부터 센 바이트, 4의 배수)
 *           countBytes (DWORD) - 바이트 수
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutWrite() → HDA_PlayPCM() → hda_mix()
 *  호출하는 곳 : HDA_Stop(), HDA_PlayPCM()
 */
static void hda_mix(QWORD at, DWORD countBytes)
{
    const short* in[HDA_MAX_SOURCES];
    short* out = (short*)gs_hdaRing;
    int n = 0, i;
    for (i = 0; i < HDA_MAX_SOURCES; i++)
        if (gs_hdaSrc[i].active) in[n++] = (const short*)gs_hdaSrc[i].ring;
    // [비트] 2비트를 내려 표본 번호로 바꾸고, 고리 안의 자리만 남긴다
    DWORD f = (DWORD)(at >> 2) & (HDA_RING_FRAMES - 1U);
    for (DWORD k = countBytes >> 2; k; k--)
    {
        int l = 0, r = 0;
        for (i = 0; i < n; i++) { l += in[i][f * 2]; r += in[i][f * 2 + 1]; }
        out[f * 2]     = (short)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        out[f * 2 + 1] = (short)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        // [비트] 고리의 끝에 닿으면 처음으로 돌아간다
        f = (f + 1U) & (HDA_RING_FRAMES - 1U);
    }
    __asm__ __volatile__("sfence" ::: "memory");
}

/**
 *  한 프로그램의 소리 바로 멈추기 (다른 프로그램의 소리와 컨트롤러는 계속 돈다)
 *
 *  입력   : owner (const void*) - HDA_PlayPCM()에 준 것과 같은 값
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutReset() → HDA_Stop()
 *  호출하는 곳 : w32_waveOutReset(), w32_waveOutClose()
 *  호출하는 함수 : Lock(), hda_advance(), memset(), hda_mix(), Unlock()
 */
void HDA_Stop(const void* owner)
{
    DriverAudio_Stop(owner);
    if (!gs_hdaReady || !gs_hdaRing) return;
    Lock(&gs_hdaMutex);
    hda_advance();
    for (int i = 0; i < HDA_MAX_SOURCES; i++)
    {
        HDA_SOURCE* src = &gs_hdaSrc[i];
        if (!src->active || src->owner != owner) continue;
        memset(src->ring, 0, HDA_RING_BYTES);
        src->active = FALSE;
        hda_mix(gs_hdaPlayed, (DWORD)(src->write - gs_hdaPlayed));
    }
    Unlock(&gs_hdaMutex);
}

/**
 *  이미 나간 소리를 고리에서 지우기. 새 소리가 없을 때 같은 소리가 되풀이되지 않게 한다
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → HDA_WatchdogTick()
 *  호출하는 곳 : StartWindowManager()
 *  호출하는 함수 : GetTickCount(), Lock(), hda_advance(), Unlock()
 */
void HDA_WatchdogTick(void)
{
    static QWORD gs_lastWatchdogMs = 0;
    if (!gs_hdaReady || !gs_hdaRing || !gs_hdaStreaming) return;
    QWORD now = GetTickCount();
    if (now - gs_lastWatchdogMs < 60ULL) return;
    gs_lastWatchdogMs = now;

    Lock(&gs_hdaMutex);
    if (gs_hdaStreaming) hda_advance();
    Unlock(&gs_hdaMutex);
}

/**
 *  프로그램의 고리 찾기. 없으면 빈자리를 준다 (gs_hdaMutex를 잡고 부른다)
 *
 *  입력   : owner (const void*) - 누구의 소리인가
 *  반환   : HDA_SOURCE* - 자리. 빈자리나 메모리가 없으면 NULL
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_waveOutWrite() → HDA_PlayPCM() → hda_source()
 *  호출하는 곳 : HDA_PlayPCM()
 *  호출하는 함수 : AllocateMemory(), memset()
 */
static HDA_SOURCE* hda_source(const void* owner)
{
    HDA_SOURCE* spare = NULL;
    for (int i = 0; i < HDA_MAX_SOURCES; i++)
    {
        HDA_SOURCE* src = &gs_hdaSrc[i];
        if (src->active) { if (src->owner == owner) return src; }
        else if (!spare || (!spare->ring && src->ring)) spare = src;
    }
    if (!spare) return NULL;
    if (!spare->ring)
    {
        spare->ring = (BYTE*)AllocateMemory(HDA_RING_BYTES);
        if (!spare->ring) return NULL;
        memset(spare->ring, 0, HDA_RING_BYTES);
    }
    spare->owner = owner;
    spare->write = 0;       // before the read cursor: HDA_PlayPCM() places it
    spare->active = TRUE;
    return spare;
}

/**
 *  소리 내기
 *
 *  기능   : 48kHz로 바꾸고(두 표본 사이를 이어 계산) 음량을 곱해 그 프로그램의 고리에 이어 넣은 뒤,
 *           다른 프로그램의 소리와 더해 카드가 읽는 고리에 쓴다
 *           고리가 거의 찼으면 넣지 않고 돌아온다 (소리가 밀리지 않게)
 *  입력   : owner (const void*) - 누구의 소리인가. 같은 값끼리는 이어지고, 다른 값끼리는 섞인다
 *           pcmData (const void*) - 소리 데이터
 *           byteLen (DWORD) - 바이트 수
 *           sampleRate (DWORD) - 1초의 표본 수 (Hz)
 *           channels (WORD) - 채널 수 (1 = 모노, 2 = 스테레오)
 *           bitsPerSample (WORD) - 표본 하나의 비트 수 (8 또는 16)
 *  반환   : BOOL - 받아들였으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → HDA_PlayPCM()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → Notify_Process() → PlayPing() → HDA_PlayTone() → HDA_PlayPCM()
 *  호출하는 곳 : HDA_PlayTone(), dsb_Play(), w32_waveOutWrite(), play_chunk()
 *  호출하는 함수 : Lock(), hda_advance(), hda_source(), hda_volume_gain256(), hda_mix(), hda_wr8(), Unlock()
 */
BOOL HDA_PlayPCM(const void* owner, const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample)
{
    // 드라이버 파일로 동작하는 사운드 카드가 먼저다
    if (DriverAudio_IsAvailable()) return DriverAudio_Play(owner, pcmData, byteLen, sampleRate, channels, bitsPerSample);
    if (!gs_hdaReady || !gs_hdaRing || !pcmData || byteLen == 0)
        return FALSE;
    if (sampleRate == 0) sampleRate = 48000;
    if (channels == 0) channels = 2;
    if (bitsPerSample != 8 && bitsPerSample != 16) bitsPerSample = 16;

    DWORD bytesPerInFrame = (DWORD)channels * (bitsPerSample / 8);
    if (bytesPerInFrame == 0) return FALSE;
    DWORD inFrames = byteLen / bytesPerInFrame;
    if (inFrames == 0) return FALSE;

    // Resample to 48kHz 16-bit stereo continuously into the 256KB DMA ring (cap single write to 500ms)
    DWORD outFrames = (DWORD)(((QWORD)inFrames * 48000ULL + (sampleRate / 2U)) / sampleRate);
    if (outFrames > 24000) outFrames = 24000;
    if (outFrames == 0) return FALSE;
    DWORD outBytes = outFrames * 4U;

    Lock(&gs_hdaMutex);
    hda_advance();
    HDA_SOURCE* src = hda_source(owner);
    if (!src)
    {
        Unlock(&gs_hdaMutex);
        return TRUE;        // too many programs at once: this one stays silent
    }
    // First packet, or this source ran dry: start again a little ahead of the read cursor
    if (src->write < gs_hdaPlayed + 192U)
        src->write = gs_hdaPlayed + HDA_LEAD_BYTES;
    // Prevent lapping hardware playhead if caller writes >1.1s ahead
    if ((DWORD)(src->write - gs_hdaPlayed) + outBytes > (HDA_RING_BYTES - 24576U))
    {
        Unlock(&gs_hdaMutex);
        return TRUE;
    }
    gs_hdaStreaming = TRUE;

    // Continuous linear-interpolated 48kHz stereo write with zero inter-frame gaps
    short* ring = (short*)src->ring;
    // [비트] 표본 하나가 4바이트라 2비트를 내려 표본 번호로 바꾸고, 고리 안의 자리만 남긴다
    DWORD wFrame = (DWORD)(src->write >> 2) & (HDA_RING_FRAMES - 1U);
    // [비트] 원래 소리에서 움직일 거리 (소수 부분이 16비트)
    QWORD phaseStep = ((QWORD)sampleRate << 16) / 48000ULL;
    QWORD phase = 0;

    for (DWORD f = 0; f < outFrames; f++)
    {
        // [비트] 위 16비트 = 표본 번호
        DWORD i0 = (DWORD)(phase >> 16);
        // [비트] 아래 16비트 = 두 표본 사이의 위치
        DWORD frac = (DWORD)(phase & 0xFFFFU);
        phase += phaseStep;
        if (i0 >= inFrames) i0 = inFrames - 1;
        DWORD i1 = (i0 + 1 < inFrames) ? (i0 + 1) : i0;

        int s0L, s0R, s1L, s1R;
        if (bitsPerSample == 8)
        {
            const BYTE* p0 = ((const BYTE*)pcmData) + i0 * channels;
            const BYTE* p1 = ((const BYTE*)pcmData) + i1 * channels;
            // [비트] 8비트(0~255)를 16비트로 넓힌다
            s0L = ((int)p0[0] - 128) << 8;
            s0R = (channels >= 2) ? (((int)p0[1] - 128) << 8) : s0L;
            s1L = ((int)p1[0] - 128) << 8;
            s1R = (channels >= 2) ? (((int)p1[1] - 128) << 8) : s1L;
        }
        else
        {
            const short* p0 = ((const short*)pcmData) + i0 * channels;
            const short* p1 = ((const short*)pcmData) + i1 * channels;
            s0L = p0[0];
            s0R = (channels >= 2) ? p0[1] : s0L;
            s1L = p1[0];
            s1R = (channels >= 2) ? p1[1] : s1L;
        }

        // [비트] 두 표본 사이를 위치에 따라 이어 계산한다
        int outL = s0L + (int)(((long)(s1L - s0L) * (long)frac) >> 16);
        int outR = s0R + (int)(((long)(s1R - s0R) * (long)frac) >> 16);

        int gain256 = hda_volume_gain256();
        if (gain256 == 0)
        {
            outL = 0;
            outR = 0;
        }
        else if (gain256 < 256)
        {
            // [비트] 음량(0~256)을 곱하고 8비트를 내린다
            outL = (outL * gain256) >> 8;
            outR = (outR * gain256) >> 8;
        }

        ring[wFrame * 2]     = (short)outL;
        ring[wFrame * 2 + 1] = (short)outR;
        // [비트] 고리의 끝에 닿으면 처음으로 돌아간다
        wFrame = (wFrame + 1U) & (HDA_RING_FRAMES - 1U);
    }

    hda_mix(src->write, outBytes);
    src->write += outBytes;

    // Start DMA RUN bit if not already running
    // [비트] 비트 1 = 실행 중
    DWORD sd = gs_hdaOutStreamOff;
    if (!(hda_rd8(sd + HDA_SD_CTL) & 0x02))
    {
        // [비트] 위 4비트 = 스트림 번호
        hda_wr8(sd + HDA_SD_CTL + 2, (BYTE)(HDA_STREAM_TAG << 4));
        hda_wr8(sd + HDA_SD_CTL, 0x02);
    }

    gs_hdaFramesPlayed += outFrames;
    Unlock(&gs_hdaMutex);
    return TRUE;
}

/**
 *  네모 물결의 소리 내기
 *
 *  입력   : freqHz (DWORD) - 높이 (Hz)
 *           durationMs (DWORD) - 길이 (ms, 최대 250)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_PlaySoundA() → HDA_PlayTone()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → Notify_Process() → PlayPing() → HDA_PlayTone()
 *  호출하는 곳 : PlayPing(), PlayUnifiedTone(), w32_PlaySoundA(), w32_MessageBeep()
 *  호출하는 함수 : AllocateMemory(), HDA_PlayPCM(), FreeMemory()
 */
void HDA_PlayTone(DWORD freqHz, DWORD durationMs)
{
    if (!HDA_IsAvailable()) return;
    if (freqHz < 50) freqHz = 440;
    if (durationMs < 20) durationMs = 100;
    if (durationMs > 250) durationMs = 250;

    DWORD frames = (48000 * durationMs) / 1000;
    short* buf = (short*)AllocateMemory(frames * 4);
    if (!buf) return;
    DWORD half = 48000 / (freqHz * 2);
    if (half == 0) half = 1;
    DWORD i;
    for (i = 0; i < frames; i++)
    {
        // [비트] 반 주기마다 부호를 바꾼다
        short v = ((i / half) & 1) ? 7000 : -7000;
        buf[i * 2] = v;
        buf[i * 2 + 1] = v;
    }
    HDA_PlayPCM((const void*)HDA_PlayTone, buf, frames * 4, 48000, 2, 16);
    FreeMemory(buf);
}
