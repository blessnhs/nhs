#include "hda.h"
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
#define HDA_REG_ICW         0x60    // 32-bit Immediate Command Write
#define HDA_REG_IRR         0x64    // 32-bit Immediate Response Read
#define HDA_REG_ICS         0x68    // 16-bit Immediate Command Status (bit 0=ICB, bit 1=IRV)

// Stream Descriptor Register Offsets (relative to stream base)
#define HDA_SD_CTL          0x00    // 24-bit (bit 0=SRST, bit 1=RUN, bits 23:20=STRM)
#define HDA_SD_STS          0x03    // 8-bit Status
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

#define HDA_BDL_COUNT       4
#define HDA_BUF_BYTES       4096    // 1024 stereo 16-bit frames = ~21.3ms @ 48kHz
#define HDA_STREAM_TAG      1
#define HDA_FMT_48K_16_ST   0x0011  // 48kHz, 16-bit, 2 channels

#pragma pack(push, 1)
typedef struct {
    QWORD addr;
    DWORD len;
    DWORD ioc;
} HDA_BDL_ENTRY;
#pragma pack(pop)

static volatile BYTE* gs_hdaMmio = NULL;
static DWORD          gs_hdaOutStreamOff = 0x80;
static BOOL           gs_hdaReady = FALSE;
static int            gs_hdaCodecAddr = -1;
static int            gs_hdaDacNid = -1;
static int            gs_hdaPinNid = -1;
static HDA_BDL_ENTRY* gs_hdaBDL = NULL;
static BYTE*          gs_hdaBufs[HDA_BDL_COUNT];
static int            gs_hdaNextBuf = 0;
static DWORD          gs_hdaFramesPlayed = 0;
static MUTEX          gs_hdaMutex;
static char           gs_hdaInfo[64] = "Not detected";

static inline BYTE  hda_rd8(DWORD off)  { return *(volatile BYTE*)(gs_hdaMmio + off); }
static inline WORD  hda_rd16(DWORD off) { return *(volatile WORD*)(gs_hdaMmio + off); }
static inline DWORD hda_rd32(DWORD off) { return *(volatile DWORD*)(gs_hdaMmio + off); }
static inline void  hda_wr8(DWORD off, BYTE v)   { *(volatile BYTE*)(gs_hdaMmio + off) = v; }
static inline void  hda_wr16(DWORD off, WORD v)  { *(volatile WORD*)(gs_hdaMmio + off) = v; }
static inline void  hda_wr32(DWORD off, DWORD v) { *(volatile DWORD*)(gs_hdaMmio + off) = v; }

static BOOL hda_send_verb(int codec, int nid, DWORD verb, DWORD param, DWORD* outResp)
{
    DWORD cmd;
    if (verb & 0xF00)
        cmd = ((DWORD)(codec & 0xF) << 28) | ((DWORD)(nid & 0xFF) << 20) |
              ((verb & 0xFFF) << 8) | (param & 0xFF);
    else
        cmd = ((DWORD)(codec & 0xF) << 28) | ((DWORD)(nid & 0xFF) << 20) |
              ((verb & 0xF) << 16) | (param & 0xFFFF);

    int spin;
    for (spin = 0; spin < 20000; spin++)
    {
        if ((hda_rd16(HDA_REG_ICS) & 1U) == 0)
            break;
        Pause();
    }
    if (hda_rd16(HDA_REG_ICS) & 1U)
        return FALSE;

    hda_wr16(HDA_REG_ICS, 2U); // Clear IRV (RW1C)
    hda_wr32(HDA_REG_ICW, cmd);
    hda_wr16(HDA_REG_ICS, 1U); // Set ICB to issue command

    for (spin = 0; spin < 20000; spin++)
    {
        WORD ics = hda_rd16(HDA_REG_ICS);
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

static void hda_setup_codec(int codec)
{
    DWORD vendor = 0, sub = 0;
    if (!hda_send_verb(codec, 0, HDA_VERB_GET_PARAM, HDA_PARAM_VENDOR_ID, &vendor) || vendor == 0 || vendor == 0xFFFFFFFFU)
        return;
    if (!hda_send_verb(codec, 0, HDA_VERB_GET_PARAM, HDA_PARAM_NODE_COUNT, &sub))
        return;

    int fgStart = (int)((sub >> 16) & 0xFF);
    int fgCount = (int)(sub & 0xFF);
    int fg;
    for (fg = fgStart; fg < fgStart + fgCount; fg++)
    {
        DWORD fgType = 0;
        if (!hda_send_verb(codec, fg, HDA_VERB_GET_PARAM, HDA_PARAM_FUNC_GROUP_TYPE, &fgType))
            continue;
        if ((fgType & 0xFF) != 0x01) // 0x01 = Audio Function Group
            continue;

        // Power up AFG to D0
        hda_send_verb(codec, fg, HDA_VERB_SET_POWER_STATE, 0x00, NULL);

        DWORD wNodes = 0;
        if (!hda_send_verb(codec, fg, HDA_VERB_GET_PARAM, HDA_PARAM_NODE_COUNT, &wNodes))
            continue;
        int wStart = (int)((wNodes >> 16) & 0xFF);
        int wCount = (int)(wNodes & 0xFF);
        int dacNid = -1, pinNid = -1;
        int n;
        for (n = wStart; n < wStart + wCount; n++)
        {
            DWORD wcap = 0;
            if (!hda_send_verb(codec, n, HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP, &wcap))
                continue;
            int wtype = (int)((wcap >> 20) & 0x0F);
            if (wtype == 0) // Audio Output (DAC)
            {
                hda_send_verb(codec, n, HDA_VERB_SET_POWER_STATE, 0x00, NULL);
                hda_send_verb(codec, n, 0x2, HDA_FMT_48K_16_ST, NULL);
                hda_send_verb(codec, n, HDA_VERB_SET_CHANNEL_STREAM, (HDA_STREAM_TAG << 4) | 0, NULL);
                hda_send_verb(codec, n, 0x3, 0xB07F, NULL); // Unmute output amp L+R
                if (dacNid < 0) dacNid = n;
            }
            else if (wtype == 4) // Pin Complex
            {
                hda_send_verb(codec, n, HDA_VERB_SET_POWER_STATE, 0x00, NULL);
                hda_send_verb(codec, n, HDA_VERB_SET_PIN_CTL, 0xC0, NULL); // OUT_EN | HP_EN
                hda_send_verb(codec, n, HDA_VERB_SET_EAPD, 0x02, NULL);    // EAPD enable (laptop speakers!)
                hda_send_verb(codec, n, 0x3, 0xB07F, NULL);                // Unmute pin output amp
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
            gs_hdaCodecAddr = codec;
            gs_hdaDacNid    = dacNid;
            gs_hdaPinNid    = pinNid;
            SPrintf(gs_hdaInfo, "Intel HDA Codec 0x%08X (DAC=%d Pin=%d)", vendor, dacNid, pinNid);
            return;
        }
    }
}

void HDA_InstallDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_hdaReady)
        return;

    WORD cmd = (WORD)pci_configRead(pciDev, PCI_COMMAND, 2);
    cmd |= 0x0006; // Memory Space + Bus Master
    pci_configWrite_word(pciDev, PCI_COMMAND, cmd);

    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    if (bar0 & 1U)
        return;
    QWORD mmioBase = (QWORD)(bar0 & ~0xFULL);
    if (((bar0 >> 1) & 3U) == 2U)
        mmioBase |= ((QWORD)bar1 << 32);
    if (mmioBase == 0)
        return;

    pci_mapMMIO((uintptr_t)mmioBase, 0x10000);
    gs_hdaMmio = (volatile BYTE*)mmioBase;
    InitializeMutex(&gs_hdaMutex);

    // Controller Reset: CRST=0 -> wait -> CRST=1 -> wait
    hda_wr32(HDA_REG_GCTL, 0);
    QWORD t0 = GetTickCount();
    while ((hda_rd32(HDA_REG_GCTL) & 1U) != 0)
    {
        if (GetTickCount() - t0 > 500ULL) break;
        Pause();
    }
    hda_wr32(HDA_REG_GCTL, 1U);
    t0 = GetTickCount();
    while ((hda_rd32(HDA_REG_GCTL) & 1U) == 0)
    {
        if (GetTickCount() - t0 > 500ULL)
            return;
        Pause();
    }

    // Wait briefly for codecs to report in STATESTS
    Sleep(5);
    WORD gcap = hda_rd16(HDA_REG_GCAP);
    int iss = (int)((gcap >> 8) & 0x0F);  // Number of Input Streams
    int oss = (int)((gcap >> 12) & 0x0F); // Number of Output Streams
    if (oss == 0)
        return;
    gs_hdaOutStreamOff = (DWORD)(0x80 + iss * 0x20);

    WORD statests = hda_rd16(HDA_REG_STATESTS);
    int codec;
    for (codec = 0; codec < 15; codec++)
    {
        if (statests & (1U << codec))
        {
            hda_setup_codec(codec);
            if (gs_hdaCodecAddr >= 0)
                break;
        }
    }
    if (gs_hdaCodecAddr < 0)
    {
        // Try codec 0 even if STATESTS wasn't latched
        hda_setup_codec(0);
    }
    if (gs_hdaCodecAddr < 0)
        return;

    // Allocate 128-byte aligned BDL + 4 * 4KB PCM buffers
    void* rawBDL = AllocateMemory(256 + sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);
    if (!rawBDL)
        return;
    gs_hdaBDL = (HDA_BDL_ENTRY*)(((QWORD)rawBDL + 127ULL) & ~127ULL);
    MemSet(gs_hdaBDL, 0, sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);

    int i;
    for (i = 0; i < HDA_BDL_COUNT; i++)
    {
        void* rawB = AllocateMemory(HDA_BUF_BYTES + 128);
        if (!rawB) return;
        gs_hdaBufs[i] = (BYTE*)(((QWORD)rawB + 127ULL) & ~127ULL);
        MemSet(gs_hdaBufs[i], 0, HDA_BUF_BYTES);
        gs_hdaBDL[i].addr = (QWORD)gs_hdaBufs[i];
        gs_hdaBDL[i].len  = HDA_BUF_BYTES;
        gs_hdaBDL[i].ioc  = 0;
    }

    // Reset Output Stream Descriptor
    DWORD sd = gs_hdaOutStreamOff;
    hda_wr8(sd + HDA_SD_CTL, 0x01); // SRST=1
    t0 = GetTickCount();
    while ((hda_rd8(sd + HDA_SD_CTL) & 0x01) == 0 && (GetTickCount() - t0) < 100ULL) Pause();
    hda_wr8(sd + HDA_SD_CTL, 0x00); // SRST=0
    t0 = GetTickCount();
    while ((hda_rd8(sd + HDA_SD_CTL) & 0x01) != 0 && (GetTickCount() - t0) < 100ULL) Pause();

    hda_wr8(sd + HDA_SD_STS, 0x1C); // Clear status bits
    hda_wr32(sd + HDA_SD_CBL, HDA_BUF_BYTES * HDA_BDL_COUNT);
    hda_wr16(sd + HDA_SD_LVI, HDA_BDL_COUNT - 1);
    hda_wr16(sd + HDA_SD_FMT, HDA_FMT_48K_16_ST);
    hda_wr32(sd + HDA_SD_BDPL, (DWORD)((QWORD)gs_hdaBDL & 0xFFFFFFFFULL));
    hda_wr32(sd + HDA_SD_BDPU, (DWORD)((QWORD)gs_hdaBDL >> 32));
    // Set stream tag = 1 (bits 23:20 -> byte at offset +2 bits 7:4)
    hda_wr8(sd + HDA_SD_CTL + 2, (BYTE)(HDA_STREAM_TAG << 4));

    gs_hdaReady = TRUE;
    Printf("[HDA] %s ready (MMIO=0x%Q, OutSD=0x%X)\n", gs_hdaInfo, mmioBase, sd);
    DebugLog_Write("HDA", "READY info='%s' mmio=0x%Q outSD=0x%X", gs_hdaInfo, mmioBase, sd);
}

BOOL HDA_IsAvailable(void)
{
    return gs_hdaReady;
}

const char* HDA_GetCodecInfo(void)
{
    return gs_hdaInfo;
}

DWORD HDA_GetFramesPlayed(void)
{
    return gs_hdaFramesPlayed;
}

BOOL HDA_PlayPCM(const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample)
{
    if (!gs_hdaReady || !pcmData || byteLen == 0)
        return FALSE;
    if (sampleRate == 0) sampleRate = 48000;
    if (channels == 0) channels = 2;
    if (bitsPerSample != 8 && bitsPerSample != 16) bitsPerSample = 16;

    DWORD bytesPerInFrame = (DWORD)channels * (bitsPerSample / 8);
    if (bytesPerInFrame == 0) return FALSE;
    DWORD inFrames = byteLen / bytesPerInFrame;
    if (inFrames == 0) return FALSE;

    // Resample to 48kHz 16-bit stereo into our cyclic BDL buffers (cap single burst to 250ms)
    DWORD outFrames = (DWORD)(((QWORD)inFrames * 48000ULL) / sampleRate);
    if (outFrames > 12000) outFrames = 12000;
    if (outFrames == 0) return FALSE;

    Lock(&gs_hdaMutex);
    DWORD sd = gs_hdaOutStreamOff;
    DWORD produced = 0;

    while (produced < outFrames)
    {
        int bi = gs_hdaNextBuf;
        gs_hdaNextBuf = (gs_hdaNextBuf + 1) % HDA_BDL_COUNT;
        short* dst = (short*)gs_hdaBufs[bi];
        DWORD chunkFrames = outFrames - produced;
        if (chunkFrames > (HDA_BUF_BYTES / 4))
            chunkFrames = HDA_BUF_BYTES / 4;

        DWORD f;
        for (f = 0; f < chunkFrames; f++)
        {
            DWORD srcIdx = (DWORD)(((QWORD)(produced + f) * sampleRate) / 48000ULL);
            if (srcIdx >= inFrames) srcIdx = inFrames - 1;
            int sL = 0, sR = 0;
            if (bitsPerSample == 8)
            {
                const BYTE* s = ((const BYTE*)pcmData) + srcIdx * channels;
                sL = ((int)s[0] - 128) << 8;
                sR = (channels >= 2) ? (((int)s[1] - 128) << 8) : sL;
            }
            else
            {
                const short* s = ((const short*)pcmData) + srcIdx * channels;
                sL = s[0];
                sR = (channels >= 2) ? s[1] : sL;
            }
            dst[f * 2]     = (short)sL;
            dst[f * 2 + 1] = (short)sR;
        }
        // Pad remainder of buffer with silence
        for (f = chunkFrames; f < (HDA_BUF_BYTES / 4); f++)
        {
            dst[f * 2]     = 0;
            dst[f * 2 + 1] = 0;
        }

        // Start RUN bit if not already running
        if ((hda_rd8(sd + HDA_SD_CTL) & 0x02) == 0)
        {
            hda_wr8(sd + HDA_SD_CTL + 2, (BYTE)(HDA_STREAM_TAG << 4));
            hda_wr8(sd + HDA_SD_CTL, 0x02);
        }

        produced += chunkFrames;
        gs_hdaFramesPlayed += chunkFrames;
    }

    Unlock(&gs_hdaMutex);
    return TRUE;
}

void HDA_PlayTone(DWORD freqHz, DWORD durationMs)
{
    if (!gs_hdaReady) return;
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
        short v = ((i / half) & 1) ? 7000 : -7000;
        buf[i * 2] = v;
        buf[i * 2 + 1] = v;
    }
    HDA_PlayPCM(buf, frames * 4, 48000, 2, 16);
    FreeMemory(buf);
}
