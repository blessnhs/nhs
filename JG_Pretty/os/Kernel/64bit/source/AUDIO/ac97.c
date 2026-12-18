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

static void ac97_out32(WORD port, DWORD val)
{
    OutPortDWord(port, val);
}

static DWORD ac97_in32(WORD port)
{
    return InPortDWord(port);
}

static void ac97_io_delay(int loops)
{
    int i;
    for (i = 0; i < loops; i++)
        InPortByte(0x80); // ~1us ISA port delay, safe before PIT/scheduler!
}

void AC97_InstallDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_bAC97Ready) return;

    // Enable Bus Master + I/O Space in PCI Command register
    WORD cmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    cmd |= 0x0005; // IO Space (bit 0) + Bus Master (bit 2)
    pci_configWrite_word(pciDev, PCI_COMMAND, cmd);

    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    if ((bar0 & 1) == 0 || (bar1 & 1) == 0)
        return;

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
    if (extId & 0x0001)
    {
        WORD extCtl = InPortWord((WORD)(gs_wNamBar + AC97_NAM_EXT_AUDIO_CTL));
        OutPortWord((WORD)(gs_wNamBar + AC97_NAM_EXT_AUDIO_CTL), (WORD)(extCtl | 0x0001));
        OutPortWord((WORD)(gs_wNamBar + AC97_NAM_PCM_FRONT_RATE), 48000);
    }

    // Allocate 32-entry BDL (aligned to 16 bytes, in < 4GB physical RAM)
    BYTE* rawBdl = (BYTE*)AllocateMemory(sizeof(AC97_BDL_ENTRY) * AC97_BDL_COUNT + 64);
    if (!rawBdl) return;
    gs_pBDL = (AC97_BDL_ENTRY*)(((QWORD)rawBdl + 15ULL) & ~15ULL);
    MemSet(gs_pBDL, 0, sizeof(AC97_BDL_ENTRY) * AC97_BDL_COUNT);

    int i;
    for (i = 0; i < AC97_BDL_COUNT; i++)
    {
        BYTE* rawBuf = (BYTE*)AllocateMemory(AC97_BUF_BYTES + 64);
        if (!rawBuf) return;
        gs_apBufs[i] = (short*)(((QWORD)rawBuf + 15ULL) & ~15ULL);
        MemSet(gs_apBufs[i], 0, AC97_BUF_BYTES);
        gs_pBDL[i].physAddr    = (DWORD)(QWORD)gs_apBufs[i];
        gs_pBDL[i].sampleCount = AC97_BUF_SAMPLES;
        gs_pBDL[i].flags       = 0;
    }

    // Reset PCM Out DMA channel
    OutPortByte((WORD)(gs_wNabmBar + AC97_PO_CR), AC97_CR_RR);
    int wait = 0;
    while ((InPortByte((WORD)(gs_wNabmBar + AC97_PO_CR)) & AC97_CR_RR) && wait++ < 2000)
        ac97_io_delay(5);

    // Program BDL physical base address
    ac97_out32((WORD)(gs_wNabmBar + AC97_PO_BDBAR), (DWORD)(QWORD)gs_pBDL);
    gs_iNextDesc = 0;
    gs_bAC97Ready = TRUE;

    Printf("   => Intel AC97 Audio Initialized (NAM=0x%X, NABM=0x%X, 48kHz Stereo DMA)\n",
           gs_wNamBar, gs_wNabmBar);
}

BOOL AC97_IsAvailable(void)
{
    return gs_bAC97Ready;
}

DWORD AC97_GetFramesPlayed(void)
{
    return gs_dwFramesPlayed;
}

static void ac97_kick_dma(int lastValidIdx)
{
    // Clear any halted/LVBCI status bits (write-1-to-clear)
    OutPortWord((WORD)(gs_wNabmBar + AC97_PO_SR), 0x001C);
    OutPortByte((WORD)(gs_wNabmBar + AC97_PO_LVI), (BYTE)(lastValidIdx & 31));
    BYTE cr = InPortByte((WORD)(gs_wNabmBar + AC97_PO_CR));
    if ((cr & AC97_CR_RPBM) == 0)
        OutPortByte((WORD)(gs_wNabmBar + AC97_PO_CR), AC97_CR_RPBM);
}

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
    BYTE civ = InPortByte((WORD)(gs_wNabmBar + AC97_PO_CIV)) & 31;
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
                    L = R = (short)(((int)src8[sf] - 128) << 7);
                }
                else
                {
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
                int g256 = (((vol * 256) / 100) + ((vol * vol * 256) / 10000)) >> 1;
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
        gs_iNextDesc = (idx + 1) & 31;
        framePos += n;
        gs_dwFramesPlayed += n;
    }

    ac97_kick_dma(lastWritten);
    Unlock(&gs_stAC97Mutex);
    return TRUE;
}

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
        buf[i] = (BYTE)(128 + (((i / halfPeriod) & 1) ? env : -env));
    }
    AC97_PlayPCM(buf, samples, 22050, 1, 8);
    FreeMemory(buf);
}
