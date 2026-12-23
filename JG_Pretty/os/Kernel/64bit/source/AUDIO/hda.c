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

static volatile BYTE* gs_hdaMmio = NULL;
static DWORD          gs_hdaOutStreamOff = 0x80;
static BOOL           gs_hdaReady = FALSE;
static int            gs_hdaCodecAddr = -1;
static int            gs_hdaDacNid = -1;
static int            gs_hdaPinNid = -1;
static HDA_BDL_ENTRY* gs_hdaBDL = NULL;
static BYTE*          gs_hdaRing = NULL;
static DWORD          gs_hdaWritePos = 0;   // Byte offset in [0 .. HDA_RING_BYTES-4]
static DWORD          gs_hdaLastLpib = 0;   // Last observed hardware LPIB
static BOOL           gs_hdaStreaming = FALSE;
static DWORD          gs_hdaFramesPlayed = 0;
static MUTEX          gs_hdaMutex;
static char           gs_hdaInfo[64] = "Not detected";
static volatile int   gs_hdaVolumePct = 80;
static volatile BOOL  gs_hdaMuted = FALSE;

static int hda_volume_gain256(void)
{
    if (gs_hdaMuted) return 0;
    int v = gs_hdaVolumePct;
    if (v <= 0) return 0;
    if (v >= 100) return 256;
    /* Smooth perceptual blend: 50% feels like half loudness, 10% stays clearly audible */
    int lin = (v * 256) / 100;
    int quad = (v * v * 256) / 10000;
    return (lin + quad) >> 1;
}

void HDA_SetVolume(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gs_hdaVolumePct = pct;
    if (pct > 0 && gs_hdaMuted) gs_hdaMuted = FALSE;
    if (pct == 0 && gs_hdaReady && gs_hdaRing)
    {
        Lock(&gs_hdaMutex);
        MemSet(gs_hdaRing, 0, HDA_RING_BYTES);
        __asm__ __volatile__("sfence" ::: "memory");
        Unlock(&gs_hdaMutex);
    }
}

int HDA_GetVolume(void)
{
    return gs_hdaVolumePct;
}

void HDA_SetMute(BOOL mute)
{
    gs_hdaMuted = mute ? TRUE : FALSE;
    if (gs_hdaMuted && gs_hdaReady && gs_hdaRing)
    {
        Lock(&gs_hdaMutex);
        MemSet(gs_hdaRing, 0, HDA_RING_BYTES);
        __asm__ __volatile__("sfence" ::: "memory");
        Unlock(&gs_hdaMutex);
    }
}

BOOL HDA_IsMuted(void)
{
    return gs_hdaMuted;
}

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
            BOOL isDigital = ((wcap & (1U << 9)) != 0);
            if (wtype == 0) // Audio Output (DAC / HDMI Digital Converter)
            {
                hda_send_verb(codec, n, HDA_VERB_SET_POWER_STATE, 0x00, NULL);
                hda_send_verb(codec, n, 0x2, HDA_FMT_48K_16_ST, NULL);
                hda_send_verb(codec, n, HDA_VERB_SET_CHANNEL_STREAM, (HDA_STREAM_TAG << 4) | 0, NULL);
                hda_send_verb(codec, n, 0x3, 0xB07F, NULL); // Unmute output amp L+R
                if (isDigital || (vendor >> 16) == 0x1002U)
                {
                    /* Enable digital audio output (HDMI/DP) for AMD 1002:AA01 and similar codecs */
                    hda_send_verb(codec, n, 0x70D, 0x01, NULL); // SET_DIGI_CONVERT_1: DIGEN=1
                    hda_send_verb(codec, n, 0x733, 0x01, NULL); // SET_CVT_CHAN_COUNT: 2 channels (N-1=1)
                }
                if (dacNid < 0) dacNid = n;
            }
            else if (wtype == 4) // Pin Complex
            {
                hda_send_verb(codec, n, HDA_VERB_SET_POWER_STATE, 0x00, NULL);
                hda_send_verb(codec, n, HDA_VERB_SET_PIN_CTL, (isDigital || (vendor >> 16) == 0x1002U) ? 0x40 : 0xC0, NULL);
                hda_send_verb(codec, n, HDA_VERB_SET_EAPD, 0x02, NULL);    // EAPD enable (laptop speakers!)
                hda_send_verb(codec, n, 0x3, 0xB07F, NULL);                // Unmute pin output amp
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

    // Allocate 128-byte aligned BDL + contiguous 256KB DMA ring buffer (16 * 16KB)
    void* rawBDL = AllocateMemory(256 + sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);
    if (!rawBDL)
        return;
    gs_hdaBDL = (HDA_BDL_ENTRY*)(((QWORD)rawBDL + 127ULL) & ~127ULL);
    MemSet(gs_hdaBDL, 0, sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);

    void* rawRing = AllocateMemory(HDA_RING_BYTES + 256);
    if (!rawRing)
        return;
    gs_hdaRing = (BYTE*)(((QWORD)rawRing + 127ULL) & ~127ULL);
    MemSet(gs_hdaRing, 0, HDA_RING_BYTES);

    int i;
    for (i = 0; i < HDA_BDL_COUNT; i++)
    {
        gs_hdaBDL[i].addr = (QWORD)(gs_hdaRing + (QWORD)i * HDA_BUF_BYTES);
        gs_hdaBDL[i].len  = HDA_BUF_BYTES;
        gs_hdaBDL[i].ioc  = 0;
    }
    gs_hdaWritePos = 0;
    gs_hdaLastLpib = 0;
    gs_hdaStreaming = FALSE;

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

static void hda_zero_ring_span(DWORD startByte, DWORD countBytes)
{
    if (!gs_hdaRing || countBytes == 0) return;
    if (countBytes >= HDA_RING_BYTES)
    {
        MemSet(gs_hdaRing, 0, HDA_RING_BYTES);
        return;
    }
    startByte %= HDA_RING_BYTES;
    DWORD first = HDA_RING_BYTES - startByte;
    if (first >= countBytes)
    {
        MemSet(gs_hdaRing + startByte, 0, countBytes);
    }
    else
    {
        MemSet(gs_hdaRing + startByte, 0, first);
        MemSet(gs_hdaRing, 0, countBytes - first);
    }
}

void HDA_Stop(void)
{
    if (!gs_hdaReady || !gs_hdaRing) return;
    Lock(&gs_hdaMutex);
    MemSet(gs_hdaRing, 0, HDA_RING_BYTES);
    __asm__ __volatile__("sfence" ::: "memory");
    DWORD sd = gs_hdaOutStreamOff;
    DWORD lpib = (hda_rd32(sd + HDA_SD_LPIB) % HDA_RING_BYTES) & ~3U;
    gs_hdaLastLpib = lpib;
    gs_hdaWritePos = (lpib + 7680U) % HDA_RING_BYTES;
    gs_hdaStreaming = FALSE;
    Unlock(&gs_hdaMutex);
}

void HDA_WatchdogTick(void)
{
    static QWORD gs_lastWatchdogMs = 0;
    if (!gs_hdaReady || !gs_hdaRing || !gs_hdaStreaming) return;
    QWORD now = GetTickCount();
    if (now - gs_lastWatchdogMs < 60ULL) return;
    gs_lastWatchdogMs = now;

    Lock(&gs_hdaMutex);
    if (!gs_hdaStreaming) { Unlock(&gs_hdaMutex); return; }
    DWORD sd = gs_hdaOutStreamOff;
    BOOL running = ((hda_rd8(sd + HDA_SD_CTL) & 0x02) != 0);
    if (!running)
    {
        gs_hdaStreaming = FALSE;
        Unlock(&gs_hdaMutex);
        return;
    }
    DWORD lpib = (hda_rd32(sd + HDA_SD_LPIB) % HDA_RING_BYTES) & ~3U;
    DWORD played = (lpib + HDA_RING_BYTES - gs_hdaLastLpib) % HDA_RING_BYTES;
    if (played > 0 && played < HDA_RING_BYTES)
        hda_zero_ring_span(gs_hdaLastLpib, played);
    gs_hdaLastLpib = lpib;

    DWORD queued = (gs_hdaWritePos + HDA_RING_BYTES - lpib) % HDA_RING_BYTES;
    /* If hardware read cursor caught/passed gs_hdaWritePos (no new PCM fed), silence ring cleanly */
    if (queued == 0 || queued > (HDA_RING_BYTES - 16384U))
    {
        MemSet(gs_hdaRing, 0, HDA_RING_BYTES);
        gs_hdaStreaming = FALSE;
    }
    __asm__ __volatile__("sfence" ::: "memory");
    Unlock(&gs_hdaMutex);
}

BOOL HDA_PlayPCM(const void* pcmData, DWORD byteLen, DWORD sampleRate, WORD channels, WORD bitsPerSample)
{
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
    DWORD sd = gs_hdaOutStreamOff;
    BOOL running = ((hda_rd8(sd + HDA_SD_CTL) & 0x02) != 0);
    DWORD lpib = running ? ((hda_rd32(sd + HDA_SD_LPIB) % HDA_RING_BYTES) & ~3U) : 0U;

    if (!running)
    {
        MemSet(gs_hdaRing, 0, HDA_RING_BYTES);
        gs_hdaLastLpib = 0;
        gs_hdaWritePos = 23040U; // 120ms safe initial lead ahead of DMA read cursor (reduces PPSSPP stutter)
        gs_hdaStreaming = TRUE;
    }
    else
    {
        // Clear already-played audio behind hardware LPIB so old samples can NEVER echo/loop
        DWORD played = (lpib + HDA_RING_BYTES - gs_hdaLastLpib) % HDA_RING_BYTES;
        if (played > 0 && played < HDA_RING_BYTES)
            hda_zero_ring_span(gs_hdaLastLpib, played);
        gs_hdaLastLpib = lpib;

        DWORD queued = (gs_hdaWritePos + HDA_RING_BYTES - lpib) % HDA_RING_BYTES;
        // If underrun/idle (hardware passed old write cursor) or first packet after silence, re-anchor 120ms ahead
        if (!gs_hdaStreaming || queued < 192U || queued > (HDA_RING_BYTES - 32768U))
        {
            gs_hdaWritePos = (lpib + 23040U) % HDA_RING_BYTES;
            queued = 23040U;
            gs_hdaStreaming = TRUE;
        }
        // Prevent lapping hardware playhead if caller writes >1.1s ahead
        if (queued + outBytes > (HDA_RING_BYTES - 24576U))
        {
            Unlock(&gs_hdaMutex);
            return TRUE;
        }
    }

    // Continuous linear-interpolated 48kHz stereo write with zero inter-frame gaps
    short* ring = (short*)gs_hdaRing;
    DWORD wFrame = gs_hdaWritePos >> 2;
    QWORD phaseStep = ((QWORD)sampleRate << 16) / 48000ULL;
    QWORD phase = 0;

    for (DWORD f = 0; f < outFrames; f++)
    {
        DWORD i0 = (DWORD)(phase >> 16);
        DWORD frac = (DWORD)(phase & 0xFFFFU);
        phase += phaseStep;
        if (i0 >= inFrames) i0 = inFrames - 1;
        DWORD i1 = (i0 + 1 < inFrames) ? (i0 + 1) : i0;

        int s0L, s0R, s1L, s1R;
        if (bitsPerSample == 8)
        {
            const BYTE* p0 = ((const BYTE*)pcmData) + i0 * channels;
            const BYTE* p1 = ((const BYTE*)pcmData) + i1 * channels;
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
            outL = (outL * gain256) >> 8;
            outR = (outR * gain256) >> 8;
        }

        ring[wFrame * 2]     = (short)outL;
        ring[wFrame * 2 + 1] = (short)outR;
        wFrame = (wFrame + 1U) & (HDA_RING_FRAMES - 1U);
    }

    gs_hdaWritePos = wFrame << 2;
    // Always maintain a 100ms (19,200-byte) silence tail right after write cursor so stops/pauses never echo
    hda_zero_ring_span(gs_hdaWritePos, 19200U);
    __asm__ __volatile__("sfence" ::: "memory");

    // Start DMA RUN bit if not already running
    if (!running)
    {
        hda_wr8(sd + HDA_SD_CTL + 2, (BYTE)(HDA_STREAM_TAG << 4));
        hda_wr8(sd + HDA_SD_CTL, 0x02);
    }

    gs_hdaFramesPlayed += outFrames;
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
