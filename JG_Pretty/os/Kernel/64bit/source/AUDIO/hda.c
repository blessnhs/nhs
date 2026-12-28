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
        memset(gs_hdaRing, 0, HDA_RING_BYTES);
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
        memset(gs_hdaRing, 0, HDA_RING_BYTES);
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

// 256 commands and 256 answers in memory, polled. Needs the controller out of reset
static BOOL hda_start_rings(void)
{
    if (!gs_hdaCorb)
    {
        BYTE* raw = (BYTE*)AllocateMemory(4096 + 1024);
        if (!raw) return FALSE;
        raw = (BYTE*)(((QWORD)raw + 1023ULL) & ~1023ULL);
        gs_hdaRirb = (volatile QWORD*)raw;          // 2 KB
        gs_hdaCorb = (DWORD*)(raw + 2048);          // 1 KB
    }
    memset((void*)gs_hdaRirb, 0, 3072);
    hda_wr8(HDA_REG_CORBCTL, 0);
    hda_wr8(HDA_REG_RIRBCTL, 0);
    QWORD t0 = GetTickCount();
    while (((hda_rd8(HDA_REG_CORBCTL) | hda_rd8(HDA_REG_RIRBCTL)) & 2U) && GetTickCount() - t0 < 50ULL) Pause();
    if ((hda_rd8(HDA_REG_CORBSIZE) & 0x40U) == 0 || (hda_rd8(HDA_REG_RIRBSIZE) & 0x40U) == 0)
    {
        DebugLog_Write("HDA", "command rings of 256 entries are not supported");
        return FALSE;
    }
    hda_wr32(HDA_REG_CORBLBASE, (DWORD)(QWORD)gs_hdaCorb);
    hda_wr32(HDA_REG_CORBLBASE + 4, (DWORD)((QWORD)gs_hdaCorb >> 32));
    hda_wr8(HDA_REG_CORBSIZE, 0x02);
    hda_wr16(HDA_REG_CORBWP, 0);
    hda_wr16(HDA_REG_CORBRP, 0x8000U);
    t0 = GetTickCount();
    while (!(hda_rd16(HDA_REG_CORBRP) & 0x8000U) && GetTickCount() - t0 < 5ULL) Pause();    // some never show it
    hda_wr16(HDA_REG_CORBRP, 0);
    t0 = GetTickCount();
    while ((hda_rd16(HDA_REG_CORBRP) & 0x8000U) && GetTickCount() - t0 < 5ULL) Pause();
    hda_wr32(HDA_REG_RIRBLBASE, (DWORD)(QWORD)gs_hdaRirb);
    hda_wr32(HDA_REG_RIRBLBASE + 4, (DWORD)((QWORD)gs_hdaRirb >> 32));
    hda_wr8(HDA_REG_RIRBSIZE, 0x02);
    hda_wr16(HDA_REG_RIRBWP, 0x8000U);
    hda_wr16(HDA_REG_RINTCNT, 1);
    hda_wr8(HDA_REG_RIRBCTL, 0x03);     // run, and note every answer in the status (interrupts are off in INTCTL)
    hda_wr8(HDA_REG_CORBCTL, 0x02);
    gs_hdaRirbRp = 0;
    return TRUE;
}

static BOOL hda_ring_verb(DWORD cmd, DWORD* outResp)
{
    WORD wp = (WORD)((hda_rd16(HDA_REG_CORBWP) + 1U) & 0xFFU);
    gs_hdaCorb[wp] = cmd;
    __asm__ __volatile__("mfence" ::: "memory");
    hda_wr16(HDA_REG_CORBWP, wp);
    QWORD t0 = GetTickCount();
    while (GetTickCount() - t0 < 20ULL)
    {
        WORD rwp = (WORD)(hda_rd16(HDA_REG_RIRBWP) & 0xFFU);
        while (gs_hdaRirbRp != rwp)
        {
            gs_hdaRirbRp = (WORD)((gs_hdaRirbRp + 1U) & 0xFFU);
            QWORD v = gs_hdaRirb[gs_hdaRirbRp];
            hda_wr8(HDA_REG_RIRBSTS, 0x05);
            if ((v >> 32) & 0x10U) continue;        // the codec speaks by itself
            if (outResp) *outResp = (DWORD)v;
            return TRUE;
        }
        Pause();
    }
    return FALSE;
}

static BOOL hda_send_verb(int codec, int nid, DWORD verb, DWORD param, DWORD* outResp)
{
    DWORD cmd;
    if (verb & 0xF00)
        cmd = ((DWORD)(codec & 0xF) << 28) | ((DWORD)(nid & 0xFF) << 20) |
              ((verb & 0xFFF) << 8) | (param & 0xFF);
    else
        cmd = ((DWORD)(codec & 0xF) << 28) | ((DWORD)(nid & 0xFF) << 20) |
              ((verb & 0xF) << 16) | (param & 0xFFFF);
    if (gs_hdaUseRings)
        return hda_ring_verb(cmd, outResp);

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

static DWORD hda_get(int codec, int nid, DWORD verb, DWORD param)
{
    DWORD v = 0;
    return hda_send_verb(codec, nid, verb, param, &v) ? v : 0;
}

// 0 dB, or the loudest step when the amplifier has no 0 dB
static DWORD hda_amp_gain(int codec, int fg, int nid, DWORD wcap, BOOL input)
{
    DWORD param = input ? 0x0D : 0x12;
    DWORD caps = hda_get(codec, (wcap & 8U) ? nid : fg, HDA_VERB_GET_PARAM, param);
    DWORD offset = caps & 0x7FU, steps = (caps >> 8) & 0x7FU;
    return offset && offset <= steps ? offset : steps;
}

// Connection number i of a widget, -1 = there is none
static int hda_connection(int codec, int nid, int index, int* count)
{
    DWORD len = hda_get(codec, nid, HDA_VERB_GET_PARAM, 0x0E);
    int entries = (int)(len & 0x7FU), n = 0, prev = 0;
    BOOL longForm = (len & 0x80U) != 0;
    int per = longForm ? 2 : 4, bits = longForm ? 16 : 8;
    DWORD word = 0;
    for (int e = 0; e < entries; e++)
    {
        if (e % per == 0) word = hda_get(codec, nid, 0xF02, (DWORD)e);
        DWORD v = (word >> ((e % per) * bits)) & (longForm ? 0xFFFFU : 0xFFU);
        BOOL range = (v >> (bits - 1)) & 1U;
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

// Opens the way from a widget back to a converter. Returns the converter
static int hda_open_path(int codec, int fg, int nid, int depth)
{
    DWORD wcap = hda_get(codec, nid, HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP);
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
        if (wcap & 2U)      // input amplifier: open this input, on a pin it belongs to recording
            if (type != 4) hda_send_verb(codec, nid, 0x3, 0x7000U | ((DWORD)i << 8) | hda_amp_gain(codec, fg, nid, wcap, TRUE), NULL);
        if (wcap & 4U)
            hda_send_verb(codec, nid, 0x3, 0xB000U | hda_amp_gain(codec, fg, nid, wcap, FALSE), NULL);
        return dac;
    }
    return -1;
}

static void hda_setup_codec(int codec, HDA_OUTPUT* out)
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
        int score = 0;
        BOOL allDigital = TRUE;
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
                hda_send_verb(codec, n, 0x3, 0xB000U | hda_amp_gain(codec, fg, n, wcap, FALSE), NULL); // Unmute output amp L+R
                if (!isDigital) allDigital = FALSE;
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
            // The jacks: what each is for, whether something is plugged in, and the way to its converter
            static const char* const kinds[16] = { "line-out", "speaker", "headphone", "cd", "spdif", "digital", "modem", "modem",
                                                   "line-in", "aux", "mic", "phone", "spdif-in", "digital-in", "?", "other" };
            for (n = wStart; n < wStart + wCount; n++)
            {
                DWORD wcap = hda_get(codec, n, HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP);
                if (((wcap >> 20) & 0x0FU) != 4) continue;
                DWORD config = hda_get(codec, n, 0xF1C, 0), pcap = hda_get(codec, n, HDA_VERB_GET_PARAM, 0x0C);
                int kind = (int)((config >> 20) & 0x0FU), way = -1;
                BOOL used = (config >> 30) != 1U;       // 1 = nothing is connected to this pin
                BOOL detect = (pcap & 4U) && !((config >> 8) & 1U);
                BOOL plugged = detect && (hda_get(codec, n, 0xF09, 0) >> 31);
                if (used && (pcap & 0x10U) && (kind <= 2 || kind == 4 || kind == 5))
                {
                    way = hda_open_path(codec, fg, n, 0);
                    int value = 0;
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

// The ring in memory is the same for all outputs, only one of them plays it
static void hda_prepare_stream(void)
{
    DWORD sd = gs_hdaOutStreamOff;
    hda_wr8(sd + HDA_SD_CTL, 0x00);     // it has to stand still before the reset
    QWORD t0 = GetTickCount();
    while ((hda_rd8(sd + HDA_SD_CTL) & 0x02) != 0 && (GetTickCount() - t0) < 100ULL) Pause();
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
}

static void hda_activate(int index)
{
    if (index < 0 || index >= gs_hdaOutCount || index == gs_hdaActive) return;
    const HDA_OUTPUT* out = &gs_hdaOut[index];
    Lock(&gs_hdaMutex);
    if (gs_hdaActive >= 0)
        hda_wr8(gs_hdaOutStreamOff + HDA_SD_CTL, 0x00);
    gs_hdaMmio         = out->mmio;
    gs_hdaOutStreamOff = out->streamOff;
    memset(gs_hdaRing, 0, HDA_RING_BYTES);
    gs_hdaWritePos = 0;
    gs_hdaLastLpib = 0;
    gs_hdaStreaming = FALSE;
    hda_prepare_stream();
    memcpy(gs_hdaInfo, out->info, sizeof(gs_hdaInfo));
    gs_hdaActive = index;
    gs_hdaReady = TRUE;
    Unlock(&gs_hdaMutex);
    DebugLog_Write("HDA", "READY info='%s' mmio=0x%Q outSD=0x%X output=%d/%d", gs_hdaInfo, (QWORD)gs_hdaMmio, gs_hdaOutStreamOff,
                   index + 1, gs_hdaOutCount);
}

static void hda_choose(void)
{
    int best = 0;
    if (gs_hdaOutCount == 0) return;
    for (int i = 1; i < gs_hdaOutCount; i++)
        if (gs_hdaOut[i].score > gs_hdaOut[best].score) best = i;
    if (gs_hdaWanted > 0 && gs_hdaWanted <= gs_hdaOutCount) best = gs_hdaWanted - 1;
    hda_activate(best);
}

void HDA_SelectOutput(int number)
{
    gs_hdaWanted = number;
    hda_choose();
}

int HDA_GetOutputCount(void)  { return gs_hdaOutCount; }
int HDA_GetActiveOutput(void) { return gs_hdaActive + 1; }

// Name for the settings, UTF-8
void HDA_GetOutputName(int number, char* text)
{
    text[0] = 0;
    if (number < 1 || number > gs_hdaOutCount) return;
    const HDA_OUTPUT* out = &gs_hdaOut[number - 1];
    DWORD v = out->vendor >> 16;
    const char* maker = v == 0x10ECU ? "Realtek" : v == 0x1002U ? "AMD" : v == 0x10DEU ? "NVIDIA" : v == 0x8086U ? "Intel" :
                        v == 0x14F1U ? "Conexant" : v == 0x111DU ? "IDT" : v == 0x1013U ? "Cirrus" : "HDA";
    sprintf(text, "%s (%s)", out->digital ? "모니터 HDMI/DP" : "스피커, 이어폰 단자", maker);
}

static BOOL hda_allocate(void)
{
    if (gs_hdaRing) return TRUE;
    // Allocate 128-byte aligned BDL + contiguous 256KB DMA ring buffer (16 * 16KB)
    void* rawBDL = AllocateMemory(256 + sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);
    if (!rawBDL)
        return FALSE;
    gs_hdaBDL = (HDA_BDL_ENTRY*)(((QWORD)rawBDL + 127ULL) & ~127ULL);
    memset(gs_hdaBDL, 0, sizeof(HDA_BDL_ENTRY) * HDA_BDL_COUNT);

    void* rawRing = AllocateMemory(HDA_RING_BYTES + 256);
    if (!rawRing)
        return FALSE;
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

// The controller must see what the processor has written to its cache
static void hda_pci_setup(pciDev_t* pciDev)
{
    if (pciDev->vendorID == 0x8086U)
    {
        pci_configWrite_byte(pciDev, 0x44, (uint8_t)(pci_configRead(pciDev, 0x44, 1) & 0xF8U));             // traffic class 0
        pci_configWrite_word(pciDev, 0x78, (uint16_t)(pci_configRead(pciDev, 0x78, 2) & ~0x0800U));         // snooping on
    }
    else if (pciDev->vendorID == 0x1002U || pciDev->vendorID == 0x1022U)
        pci_configWrite_byte(pciDev, 0x42, (uint8_t)((pci_configRead(pciDev, 0x42, 1) & 0xF8U) | 0x02U));
    else if (pciDev->vendorID == 0x10DEU)
        pci_configWrite_byte(pciDev, 0x4E, (uint8_t)(pci_configRead(pciDev, 0x4E, 1) | 0x0FU));
}

// Fills gs_hdaOut with the codecs of the controller in gs_hdaMmio
static void hda_probe(pciDev_t* pciDev, QWORD mmioBase)
{
    // Controller Reset: CRST=0 -> wait -> CRST=1 -> wait
    hda_wr32(HDA_REG_GCTL, 0);
    QWORD t0 = GetTickCount();
    while ((hda_rd32(HDA_REG_GCTL) & 1U) != 0)
    {
        if (GetTickCount() - t0 > 500ULL) break;
        Pause();
    }
    Sleep(1);
    hda_wr32(HDA_REG_GCTL, 1U);
    t0 = GetTickCount();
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
    int iss = (int)((gcap >> 8) & 0x0F);  // Number of Input Streams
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
        while (((hda_rd8(HDA_REG_CORBCTL) | hda_rd8(HDA_REG_RIRBCTL)) & 2U) && GetTickCount() - t0 < 50ULL) Pause();
        gs_hdaUseRings = FALSE;
    }
}

// Called for every controller. Returns TRUE when it can play
BOOL HDA_InstallDevice(pciDev_t* pciDev)
{
    if (!pciDev || gs_hdaOutCount >= HDA_MAX_OUTPUTS)
        return FALSE;

    DWORD bar0 = pci_configRead(pciDev, PCI_BAR0, 4);
    DWORD bar1 = pci_configRead(pciDev, PCI_BAR1, 4);
    if (bar0 & 1U)
        return FALSE;
    QWORD mmioBase = (QWORD)(bar0 & ~0xFULL);
    if (((bar0 >> 1) & 3U) == 2U)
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
        memset(gs_hdaRing, 0, HDA_RING_BYTES);
        return;
    }
    startByte %= HDA_RING_BYTES;
    DWORD first = HDA_RING_BYTES - startByte;
    if (first >= countBytes)
    {
        memset(gs_hdaRing + startByte, 0, countBytes);
    }
    else
    {
        memset(gs_hdaRing + startByte, 0, first);
        memset(gs_hdaRing, 0, countBytes - first);
    }
}

void HDA_Stop(void)
{
    if (!gs_hdaReady || !gs_hdaRing) return;
    Lock(&gs_hdaMutex);
    memset(gs_hdaRing, 0, HDA_RING_BYTES);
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
        memset(gs_hdaRing, 0, HDA_RING_BYTES);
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
        memset(gs_hdaRing, 0, HDA_RING_BYTES);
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
