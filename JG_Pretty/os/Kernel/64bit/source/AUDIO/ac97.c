/**
 *  파일 : AUDIO/ac97.c
 *
 *  전체 기능 : AC97 사운드 드라이버: 오래된 PC와 가상 컴퓨터의 사운드 칩
 *    버퍼 32개를 돌아가며 채우고, 마지막으로 채운 번호를 알리면 칩이 거기까지 차례로 재생한다
 *
 *  이 파일을 쓰는 곳 : WIN32/Win32DirectX.c, SettingsApp.c, DriverManager.c, Notify.c, WIN32/Win32GUI.c, WIN32/WoW64Com.c
 */
#include "ac97.h"
#include "hda.h"
#include "../AssemblyUtility.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"
#include "../Synchronization.h"

// Intel ICH AC97 Mixer (NAMBAR) Registers
#define AC97_NAM_RESET          0x00
#define AC97_NAM_MASTER_VOL     0x02
#define AC97_NAM_PCM_OUT_VOL    0x18
#define AC97_NAM_EXT_AUDIO_ID   0x28
#define AC97_NAM_EXT_AUDIO_CTL  0x2A
#define AC97_NAM_PCM_FRONT_RATE 0x2C

// Intel ICH AC97 Bus Master (NABMBAR) PCM Out Registers (offset 0x10)
#define AC97_PO_BDBAR           0x10  // Buffer Descriptor List Base Address (32-bit phys)
#define AC97_PO_CIV             0x14  // Current Index Value (8-bit)
#define AC97_PO_LVI             0x15  // Last Valid Index (8-bit)
#define AC97_PO_SR              0x16  // Status Register (16-bit)
#define AC97_PO_PICB            0x18  // Position in Current Buffer (16-bit)
#define AC97_PO_CR              0x1B  // Control Register (8-bit)
#define AC97_GLOB_CNT           0x2C  // Global Control (32-bit)
#define AC97_GLOB_STA           0x30  // Global Status (32-bit)

#define AC97_CR_RPBM            0x01  // Run/Pause Bus Master
#define AC97_CR_RR              0x02  // Reset Registers

#define AC97_BDL_COUNT          32
#define AC97_BUF_SAMPLES        2048  // 2048 16-bit samples = 4096 bytes = ~21.3ms @ 48kHz stereo
#define AC97_BUF_BYTES          (AC97_BUF_SAMPLES * 2)

#pragma pack(push, 1)
typedef struct {
    DWORD physAddr;
    WORD  sampleCount; // number of 16-bit samples (not bytes!)
    WORD  flags;       // bit15=IOC, bit14=BUP
} AC97_BDL_ENTRY;
#pragma pack(pop)

static BOOL            gs_bAC97Ready = FALSE;
static WORD            gs_wNamBar = 0;
static WORD            gs_wNabmBar = 0;
static AC97_BDL_ENTRY* gs_pBDL = NULL;
static short*          gs_apBufs[AC97_BDL_COUNT];
static int             gs_iNextDesc = 0;
static DWORD           gs_dwFramesPlayed = 0;
static MUTEX           gs_stAC97Mutex;

/**
 *  32비트 레지스터 쓰기
 *
 *  입력   : port (WORD) - I/O 포트
 *           val (DWORD) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_ac97() → (콜백) AC97_InstallDevice() → ac97_out32()
 *  호출하는 곳 : AC97_InstallDevice()
 *  호출하는 함수 : OutPortDWord
 */
static void ac97_out32(WORD port, DWORD val)
{
    OutPortDWord(port, val);
}

/**
 *  32비트 레지스터 읽기
 *
 *  입력   : port (WORD) - I/O 포트
 *  반환   : DWORD - 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : InPortDWord
 */
static DWORD ac97_in32(WORD port)
{
    return InPortDWord(port);
}

/**
 *  아주 짧게 기다리기 (쓰지 않는 포트를 읽는다)
 *
 *  입력   : loops (int) - 읽을 횟수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_ac97() → (콜백) AC97_InstallDevice() → ac97_io_delay()
 *  호출하는 곳 : AC97_InstallDevice()
 *  호출하는 함수 : InPortByte
 */
static void ac97_io_delay(int loops)
{
    int i;
    for (i = 0; i < loops; i++)
        InPortByte(0x80); // ~1us ISA port delay, safe before PIT/scheduler!
}

/**
 *  PCI에서 찾은 AC97 칩 초기화: 켜기 → 버퍼 만들기 → 음량 → 48kHz
 *
 *  입력   : pciDev (pciDev_t*) - PCI 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_ac97() → (콜백) AC97_InstallDevice()
 *  호출하는 곳 : dm_start_ac97()(주소를 넘김)
 *  호출하는 함수 : pci_configRead(), pci_configWrite_word(), InitializeMutex(), ac97_out32(), ac97_io_delay(), OutPortWord, InPortWord, AllocateMemory(), memset(), OutPortByte 외 2개
 */
void AC97_InstallDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_bAC97Ready) return;

    // Enable Bus Master + I/O Space in PCI Command register
    WORD cmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    // [비트] 비트 0 = I/O 접근, 비트 2 = DMA
    cmd |= 0x0005; // IO Space (bit 0) + Bus Master (bit 2)
    pci_configWrite_word(pciDev, PCI_COMMAND, cmd);

    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    // [비트] 비트 0이 1이어야 I/O 포트다
    if ((bar0 & 1) == 0 || (bar1 & 1) == 0)
        return;

    // [비트] 아래 2비트는 표시라 지운다
    gs_wNamBar  = (WORD)(bar0 & 0xFFFC);
    gs_wNabmBar = (WORD)(bar1 & 0xFFFC);
    if (gs_wNamBar == 0 || gs_wNabmBar == 0)
        return;

    InitializeMutex(&gs_stAC97Mutex);

    // Cold reset AC97 link
    ac97_out32((WORD)(gs_wNabmBar + AC97_GLOB_CNT), 0x00000002);
    ac97_io_delay(2000);

    // Reset mixer & unmute Master + PCM Out volumes (0x0000 = 0dB max unmuted)
    OutPortWord((WORD)(gs_wNamBar + AC97_NAM_RESET), 0x0000);
    ac97_io_delay(1000);
    OutPortWord((WORD)(gs_wNamBar + AC97_NAM_MASTER_VOL), 0x0404);
    OutPortWord((WORD)(gs_wNamBar + AC97_NAM_PCM_OUT_VOL), 0x0404);

    // Try enabling VRA and set 48000 Hz output rate
    WORD extId = InPortWord((WORD)(gs_wNamBar + AC97_NAM_EXT_AUDIO_ID));
    // [비트] 비트 0 = 표본 속도를 바꿀 수 있는 칩
    if (extId & 0x0001)
    {
        WORD extCtl = InPortWord((WORD)(gs_wNamBar + AC97_NAM_EXT_AUDIO_CTL));
        // [비트] 표본 속도 바꾸기를 켠다
        OutPortWord((WORD)(gs_wNamBar + AC97_NAM_EXT_AUDIO_CTL), (WORD)(extCtl | 0x0001));
        OutPortWord((WORD)(gs_wNamBar + AC97_NAM_PCM_FRONT_RATE), 48000);
    }

    // Allocate 32-entry BDL (aligned to 16 bytes, in < 4GB physical RAM)
    BYTE* rawBdl = (BYTE*)AllocateMemory(sizeof(AC97_BDL_ENTRY) * AC97_BDL_COUNT + 64);
    if (!rawBdl) return;
    // [비트] 16의 배수로 올린다
    gs_pBDL = (AC97_BDL_ENTRY*)(((QWORD)rawBdl + 15ULL) & ~15ULL);
    memset(gs_pBDL, 0, sizeof(AC97_BDL_ENTRY) * AC97_BDL_COUNT);

    int i;
    for (i = 0; i < AC97_BDL_COUNT; i++)
    {
        BYTE* rawBuf = (BYTE*)AllocateMemory(AC97_BUF_BYTES + 64);
        if (!rawBuf) return;
        // [비트] 16의 배수로 올린다
        gs_apBufs[i] = (short*)(((QWORD)rawBuf + 15ULL) & ~15ULL);
        memset(gs_apBufs[i], 0, AC97_BUF_BYTES);
        gs_pBDL[i].physAddr    = (DWORD)(QWORD)gs_apBufs[i];
        gs_pBDL[i].sampleCount = AC97_BUF_SAMPLES;
        gs_pBDL[i].flags       = 0;
    }

    // Reset PCM Out DMA channel
    OutPortByte((WORD)(gs_wNabmBar + AC97_PO_CR), AC97_CR_RR);
    int wait = 0;
    // [비트] 초기화가 끝나면 이 비트가 0이 된다
    while ((InPortByte((WORD)(gs_wNabmBar + AC97_PO_CR)) & AC97_CR_RR) && wait++ < 2000)
        ac97_io_delay(5);

    // Program BDL physical base address
    ac97_out32((WORD)(gs_wNabmBar + AC97_PO_BDBAR), (DWORD)(QWORD)gs_pBDL);
    gs_iNextDesc = 0;
    gs_bAC97Ready = TRUE;

    printf("   => Intel AC97 Audio Initialized (NAM=0x%X, NABM=0x%X, 48kHz Stereo DMA)\n",
           gs_wNamBar, gs_wNabmBar);
}

/**
 *  소리를 낼 수 있는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 있으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → AC97_IsAvailable()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → Notify_Process() → PlayPing() → AC97_IsAvailable()
 *  호출하는 곳 : dm_start_ac97()(주소를 넘김), PlayPing(), PlayUnifiedTone(), DrawSettingsUI(), dsb_Play(), w32_waveOutGetNumDevs(), w32_waveOutOpen(), w32_waveOutWrite() 외 3곳
 */
BOOL AC97_IsAvailable(void)
{
    return gs_bAC97Ready;
}

/**
 *  지금까지 넣은 표본 수
 *
 *  입력   : 없음
 *  반환   : DWORD - 수
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → DrawSettingsUI() → AC97_GetFramesPlayed()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_SetDisplayResolution() → SetDisplayResolution() → Panel_OnResolutionChanged() → Panel_RedrawDesktop() → InitializeDesktopLauncher() → [gs_vstPrograms] SettingsAppTask() → DrawSettingsUI() → AC97_GetFramesPlayed()
 *  호출하는 곳 : DrawSettingsUI()
 */
DWORD AC97_GetFramesPlayed(void)
{
    return gs_dwFramesPlayed;
}

/**
 *  마지막으로 채운 버퍼 번호를 알리고, 멈춰 있으면 재생 시작하기
 *
 *  입력   : lastValidIdx (int) - 버퍼 번호
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → AC97_PlayPCM() → ac97_kick_dma()
 *           또는 부트로더 → START → Main() → … → Notify_Process() → PlayPing() → AC97_PlayTone() → AC97_PlayPCM() → ac97_kick_dma()
 *  호출하는 곳 : AC97_PlayPCM()
 *  호출하는 함수 : OutPortWord, OutPortByte, InPortByte
 */
static void ac97_kick_dma(int lastValidIdx)
{
    // Clear any halted/LVBCI status bits (write-1-to-clear)
    OutPortWord((WORD)(gs_wNabmBar + AC97_PO_SR), 0x001C);
    // [비트] 버퍼가 32개라 아래 5비트만 쓴다
    OutPortByte((WORD)(gs_wNabmBar + AC97_PO_LVI), (BYTE)(lastValidIdx & 31));
    BYTE cr = InPortByte((WORD)(gs_wNabmBar + AC97_PO_CR));
    // [비트] 비트 0 = 재생 중
    if ((cr & AC97_CR_RPBM) == 0)
        OutPortByte((WORD)(gs_wNabmBar + AC97_PO_CR), AC97_CR_RPBM);
}

/**
 *  소리 내기 (48kHz로 바꾸고 음량을 곱해 버퍼에 넣는다)
 *
 *  입력   : pcmData (const void*) - 소리 데이터
 *           byteLen (DWORD) - 바이트 수
 *           sampleRate (DWORD) - 1초의 표본 수 (Hz)
 *           channels (WORD) - 채널 수 (1 = 모노, 2 = 스테레오)
 *           bitsPerSample (WORD) - 표본 하나의 비트 수 (8 또는 16)
 *  반환   : BOOL - 받아들였으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vDSBufVtbl] dsb_Play() → AC97_PlayPCM()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → Notify_Process() → PlayPing() → AC97_PlayTone() → AC97_PlayPCM()
 *  호출하는 곳 : AC97_PlayTone(), dsb_Play(), w32_waveOutWrite(), play_chunk()
 *  호출하는 함수 : Lock(), InPortWord, InPortByte, HDA_IsMuted(), HDA_GetVolume(), ac97_kick_dma(), Unlock()
 */
BOOL AC97_PlayPCM(const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample)
{
    if (!gs_bAC97Ready || !pcmData || byteLen == 0) return FALSE;
    if (sampleRate < 4000 || sampleRate > 96000) sampleRate = 22050;
    if (channels != 1 && channels != 2) channels = 1;
    if (bitsPerSample != 8 && bitsPerSample != 16) bitsPerSample = 8;

    DWORD bytesPerFrame = (DWORD)channels * (DWORD)(bitsPerSample / 8);
    DWORD srcFrames = byteLen / bytesPerFrame;
    if (srcFrames == 0) return FALSE;

    // Resample to 48000 Hz 16-bit stereo
    DWORD outFrames = (DWORD)(((QWORD)srcFrames * 48000ULL) / (QWORD)sampleRate);
    if (outFrames == 0) return FALSE;
    if (outFrames > 48000 * 2) outFrames = 48000 * 2; // Cap single burst to 2s

    Lock(&gs_stAC97Mutex);

    // Sync descriptor index ahead of current hardware CIV if DMA was halted
    WORD sr = InPortWord((WORD)(gs_wNabmBar + AC97_PO_SR));
    // [비트] 아래 5비트 = 지금 재생 중인 버퍼
    BYTE civ = InPortByte((WORD)(gs_wNabmBar + AC97_PO_CIV)) & 31;
    // [비트] 비트 0 = 재생이 멈췄다
    if (sr & 0x0001) // DCH (DMA Controller Halted)
    {
        gs_iNextDesc = (int)civ;
    }

    const BYTE*  src8  = (const BYTE*)pcmData;
    const short* src16 = (const short*)pcmData;
    DWORD framePos = 0;
    int lastWritten = gs_iNextDesc;

    while (framePos < outFrames)
    {
        // [비트] 32개를 돌아가며 쓴다
        int idx = gs_iNextDesc & 31;
        short* dst = gs_apBufs[idx];
        DWORD chunkFrames = AC97_BUF_SAMPLES / 2; // stereo pairs per buffer (1024 frames)
        DWORD remain = outFrames - framePos;
        DWORD n = (remain < chunkFrames) ? remain : chunkFrames;

        DWORD i;
        for (i = 0; i < n; i++)
        {
            DWORD sf = (DWORD)(((QWORD)(framePos + i) * (QWORD)sampleRate) / 48000ULL);
            if (sf >= srcFrames) sf = srcFrames - 1;
            short L = 0, R = 0;
            if (bitsPerSample == 8)
            {
                if (channels == 1)
                {
                    // [비트] 8비트(0~255)를 16비트로 넓힌다
                    L = R = (short)(((int)src8[sf] - 128) << 7);
                }
                else
                {
                    // [비트] 8비트(0~255)를 16비트로 넓힌다
                    L = (short)(((int)src8[sf * 2] - 128) << 7);
                    R = (short)(((int)src8[sf * 2 + 1] - 128) << 7);
                }
            }
            else
            {
                if (channels == 1)
                {
                    L = R = src16[sf];
                }
                else
                {
                    L = src16[sf * 2];
                    R = src16[sf * 2 + 1];
                }
            }
            int vol = HDA_IsMuted() ? 0 : HDA_GetVolume();
            if (vol <= 0)
            {
                L = 0; R = 0;
            }
            else if (vol < 100)
            {
                // [비트] 직선과 제곱의 평균을 음량으로 쓴다 (HDA와 같다)
                int g256 = (((vol * 256) / 100) + ((vol * vol * 256) / 10000)) >> 1;
                // [비트] 음량(0~256)을 곱하고 8비트를 내린다
                L = (short)(((int)L * g256) >> 8);
                R = (short)(((int)R * g256) >> 8);
            }
            dst[i * 2]     = L;
            dst[i * 2 + 1] = R;
        }
        // Pad remainder of buffer with silence so DMA ends cleanly
        for (i = n; i < chunkFrames; i++)
        {
            dst[i * 2]     = 0;
            dst[i * 2 + 1] = 0;
        }

        gs_pBDL[idx].sampleCount = (WORD)(n * 2);
        gs_pBDL[idx].flags = 0;
        lastWritten = idx;
        // [비트] 32개를 돌아가며 쓴다
        gs_iNextDesc = (idx + 1) & 31;
        framePos += n;
        gs_dwFramesPlayed += n;
    }

    ac97_kick_dma(lastWritten);
    Unlock(&gs_stAC97Mutex);
    return TRUE;
}

/**
 *  네모 물결의 소리 내기 (점점 작아진다)
 *
 *  입력   : freqHz (DWORD) - 높이 (Hz)
 *           durationMs (DWORD) - 길이 (ms, 최대 500)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vDXExports] w32_PlaySoundA() → AC97_PlayTone()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → Notify_Process() → PlayPing() → AC97_PlayTone()
 *  호출하는 곳 : PlayPing(), PlayUnifiedTone(), w32_PlaySoundA(), w32_MessageBeep()
 *  호출하는 함수 : AllocateMemory(), AC97_PlayPCM(), FreeMemory()
 */
void AC97_PlayTone(DWORD freqHz, DWORD durationMs)
{
    if (!gs_bAC97Ready || freqHz < 50 || freqHz > 8000 || durationMs == 0) return;
    if (durationMs > 500) durationMs = 500;
    DWORD samples = (22050 * durationMs) / 1000;
    BYTE* buf = (BYTE*)AllocateMemory(samples);
    if (!buf) return;
    DWORD halfPeriod = 22050 / (freqHz * 2);
    if (halfPeriod == 0) halfPeriod = 1;
    DWORD i;
    for (i = 0; i < samples; i++)
    {
        int env = 48 - (int)((i * 44) / samples);
        // [비트] 반 주기마다 부호를 바꾼다
        buf[i] = (BYTE)(128 + (((i / halfPeriod) & 1) ? env : -env));
    }
    AC97_PlayPCM(buf, samples, 22050, 1, 8);
    FreeMemory(buf);
}
