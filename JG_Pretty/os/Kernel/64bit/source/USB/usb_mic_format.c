/**
 *  파일 : USB/usb_mic_format.c
 *
 *  전체 기능 : USB 마이크의 설명자 해석과 소리 형식 변환
 *    장치나 커널 함수를 쓰지 않으므로 다른 컴퓨터에서도 그대로 컴파일해 시험할 수 있다
 *
 *  이 파일을 쓰는 곳 : USB/usb_mic.c, WIN32/WaveIn.c
 */
#include "usb_mic_format.h"
#include "../Utility.h"

#define DT_INTERFACE     4
#define DT_ENDPOINT      5
#define DT_CS_INTERFACE  0x24
#define DT_CS_ENDPOINT   0x25

/**
 *  소리 제어 인터페이스에서 번호가 id인 유닛의 설명자 찾기
 *
 *  입력   : desc (const BYTE*) - 구성 설명자 전체
 *           size (DWORD) - 바이트 수
 *           id (BYTE) - 터미널, 유닛, 시계의 번호
 *  반환   : const BYTE* - 설명자, 없으면 0
 *  콜스택 : (태스크) mic_task() → mic_start() → Mic_FindFormat() → mic_unit()
 *  호출하는 곳 : mic_follow_path()
 */
static const BYTE* mic_unit(const BYTE* desc, DWORD size, BYTE id)
{
    DWORD p = 0;
    BOOL inControl = FALSE;
    while (p + 2 <= size && desc[p] >= 2 && p + desc[p] <= size)
    {
        const BYTE* d = desc + p;
        if (d[1] == DT_INTERFACE && d[0] >= 9)
            inControl = d[5] == 1 && d[6] == 1;
        else if (inControl && d[1] == DT_CS_INTERFACE && d[0] >= 5 && d[2] >= 2 && d[3] == id)
            return d;
        p += d[0];
    }
    return 0;
}

/**
 *  USB로 나가는 터미널에서 마이크 쪽으로 거슬러 가며 음량 유닛과 시계 찾기
 *
 *  입력   : desc (const BYTE*) - 구성 설명자 전체
 *           size (DWORD) - 바이트 수
 *           terminal (BYTE) - 스트림 인터페이스가 이어진 터미널의 번호
 *  출력   : f (MIC_FORMAT*) - featureUnitId, terminalType, clockId를 채운다
 *  반환   : 없음
 *  콜스택 : (태스크) mic_task() → mic_start() → Mic_FindFormat() → mic_follow_path()
 *  호출하는 곳 : Mic_FindFormat()
 *  호출하는 함수 : mic_unit()
 */
static void mic_follow_path(const BYTE* desc, DWORD size, BYTE terminal, MIC_FORMAT* f)
{
    BYTE id = terminal;
    int step;
    for (step = 0; step < 16; step++) // a damaged descriptor could go round
    {
        const BYTE* d = mic_unit(desc, size, id);
        if (!d) return;
        switch (d[2])
        {
        case 0x02: // Input Terminal
            // [비트] 두 바이트를 합친 터미널의 종류
            if (d[0] >= 6) f->terminalType = (WORD)(d[4] | (d[5] << 8));
            if (f->uac2 && !f->clockId && d[0] >= 8) f->clockId = d[7];
            return;
        case 0x03: // Output Terminal
            if (d[0] < 9) return;
            if (f->uac2) f->clockId = d[8];
            id = d[7];
            break;
        case 0x04: // Mixer, Selector: the first input
        case 0x05:
            if (d[0] < 6) return;
            id = d[5];
            break;
        case 0x06: // Feature Unit
            if (!f->featureUnitId) f->featureUnitId = id;
            id = d[4];
            break;
        case 0x07: // UAC 1 processing unit, UAC 2 effect unit
            if (d[0] < 8) return;
            id = f->uac2 ? d[6] : d[7];
            break;
        case 0x08: // UAC 1 extension unit, UAC 2 processing unit
            if (d[0] < 8) return;
            id = d[7];
            break;
        default:
            return;
        }
    }
}

/**
 *  시계의 번호가 선택기나 배율기를 가리키면 실제 시계까지 따라가기 (UAC 2)
 *
 *  입력   : desc (const BYTE*) - 구성 설명자 전체
 *           size (DWORD) - 바이트 수
 *           id (BYTE) - 시계 엔티티의 번호
 *  반환   : BYTE - 시계(Clock Source)의 번호. 따라갈 수 없으면 id
 *  콜스택 : (태스크) mic_task() → mic_start() → Mic_FindFormat() → mic_clock()
 *  호출하는 곳 : Mic_FindFormat()
 *  호출하는 함수 : mic_unit()
 */
static BYTE mic_clock(const BYTE* desc, DWORD size, BYTE id)
{
    int step;
    for (step = 0; step < 4; step++)
    {
        const BYTE* d = mic_unit(desc, size, id);
        if (!d) break;
        if (d[2] == 0x0B && d[0] >= 6) id = d[5];      // Clock Selector: the first input
        else if (d[2] == 0x0C && d[0] >= 5) id = d[4]; // Clock Multiplier
        else break;
    }
    return id;
}

/**
 *  마이크로 쓸 형식 하나를 고르기
 *
 *  기능   : 설명자에 있는 받기 스트림을 모두 보고 16비트, 48000Hz에 가까운 것을 고른다.
 *           스피커의 속도를 알려 주는 되먹임 엔드포인트는 마이크가 아니므로 건너뛴다
 *  입력   : desc (const BYTE*) - 구성 설명자 전체
 *           size (DWORD) - 바이트 수
 *           fullSpeed (BOOL) - 1ms마다 한 패킷을 보내는 장치이면 TRUE
 *  출력   : out (MIC_FORMAT*) - 고른 형식
 *  반환   : BOOL - 쓸 수 있는 마이크가 있으면 TRUE
 *  콜스택 : (태스크) … → usb_setupDevice() → usb_setupAudio() → Mic_FindFormat()
 *  호출하는 곳 : usb_setupAudio()
 *  호출하는 함수 : mic_follow_path(), mic_clock(), memset()
 */
BOOL Mic_FindFormat(const BYTE* desc, DWORD size, BOOL fullSpeed, MIC_FORMAT* out)
{
    MIC_FORMAT cur;
    BYTE acInterface = 0, terminal = 0;
    BOOL uac2 = FALSE, streaming = FALSE, pcm = FALSE, hasOut = FALSE;
    int bestScore = 0;
    BYTE bestTerminal = 0;
    DWORD p = 0;

    memset(&cur, 0, sizeof(cur));
    memset(out, 0, sizeof(*out));
    while (p + 2 <= size && desc[p] >= 2 && p + desc[p] <= size)
    {
        const BYTE* d = desc + p;
        BYTE len = d[0];
        p += len;
        if (d[1] == DT_INTERFACE && len >= 9)
        {
            memset(&cur, 0, sizeof(cur));
            if (d[5] == 1 && d[6] == 1) { acInterface = d[2]; uac2 = d[7] == 0x20; }
            streaming = d[5] == 1 && d[6] == 2 && d[3] > 0;
            cur.interfaceNum = d[2];
            cur.altSetting = d[3];
            cur.uac2 = uac2;
            pcm = hasOut = FALSE;
            terminal = 0;
        }
        else if (!streaming)
            continue;
        else if (d[1] == DT_CS_INTERFACE && len >= 4 && d[2] == 1) // AS_GENERAL
        {
            terminal = d[3];
            if (uac2 && len >= 11)
            {
                // [비트] 비트 0 = PCM
                pcm = d[5] == 1 && (d[6] & 1);
                cur.channels = d[10];
            }
            else if (!uac2 && len >= 7)
                pcm = d[5] == 1 && d[6] == 0;
        }
        else if (d[1] == DT_CS_INTERFACE && len >= 6 && d[2] == 2 && d[3] == 1) // FORMAT_TYPE_I
        {
            if (uac2) { cur.subframeSize = d[4]; cur.bitDepth = d[5]; }
            else if (len >= 8)
            {
                int i;
                cur.channels = d[4]; cur.subframeSize = d[5]; cur.bitDepth = d[6];
                cur.rateCount = 0;
                // [비트] 표본 속도는 낮은 바이트가 먼저인 3바이트
                #define RATE3(q) ((DWORD)(q)[0] | ((DWORD)(q)[1] << 8) | ((DWORD)(q)[2] << 16))
                if (d[7] == 0 && len >= 14)
                {
                    static const DWORD want[] = { 48000, 44100, 32000, 16000 };
                    DWORD low = RATE3(d + 8), high = RATE3(d + 11);
                    for (i = 0; i < 4; i++)
                        if (want[i] >= low && want[i] <= high) cur.rates[cur.rateCount++] = want[i];
                    if (!cur.rateCount) cur.rates[cur.rateCount++] = high;
                }
                for (i = 0; i < d[7] && 11 + i * 3 <= len; i++)
                {
                    DWORD v = RATE3(d + 8 + i * 3);
                    if (cur.rateCount < MIC_MAX_RATES) cur.rates[cur.rateCount++] = v;
                    else if (v == 48000) cur.rates[MIC_MAX_RATES - 1] = v;
                }
            }
        }
        else if (d[1] == DT_ENDPOINT && len >= 7)
        {
            int score, i;
            DWORD perSecond, room, frame;
            // [비트] 비트 1~0 = 전송 종류 (1 = 등시), 비트 5~4 = 쓰임 (1 = 되먹임), 주소의 비트 7 = 받기
            if ((d[3] & 3) != 1) continue;
            if (!(d[2] & 0x80)) { hasOut = TRUE; continue; }
            if (hasOut || (d[3] & 0x30) == 0x10 || (d[2] & 0x0F) == 0) continue;
            if (!pcm || !cur.channels || cur.subframeSize < 1 || cur.subframeSize > 4) continue;
            if (!uac2 && !cur.rateCount) continue;

            cur.epAddr = d[2];
            cur.epMps = (WORD)(d[4] | (d[5] << 8));
            cur.epInterval = d[6];
            cur.rateControl = FALSE;
            // The class descriptor of the endpoint follows it
            if (!uac2 && p + 4 <= size && desc[p] >= 4 && desc[p + 1] == DT_CS_ENDPOINT && p + desc[p] <= size)
                // [비트] 비트 0 = 표본 속도를 바꿀 수 있다
                cur.rateControl = desc[p + 3] & 1;

            // What fits into the packets of one second
            i = cur.epInterval < 1 ? 0 : cur.epInterval > 16 ? 15 : cur.epInterval - 1;
            perSecond = (fullSpeed ? 1000U : 8000U) >> i;
            // [비트] 비트 10~0 = 패킷 크기, 비트 12~11 = 한 번에 더 보내는 수
            room = (DWORD)(cur.epMps & 0x7FF) * (1U + ((cur.epMps >> 11) & 3));
            frame = (DWORD)cur.channels * cur.subframeSize;

            cur.rate = 0;
            for (i = 0; i < cur.rateCount; i++)
            {
                DWORD v = cur.rates[i];
                if (v < 4000 || v > 192000 || !perSecond || (v / perSecond) * frame > room) continue;
                if (cur.rate == 48000) break;
                if (v == 48000 || !cur.rate || (cur.rate != 44100 && (v == 44100 || (v > cur.rate && v <= 48000) || cur.rate > 48000)))
                    cur.rate = v;
            }
            if (uac2) cur.rate = 48000; // asked from the device later
            if (!cur.rate || !perSecond || (cur.rate / perSecond) * frame > room) continue;

            score = 1 + (cur.rate == 48000 ? 40 : cur.rate == 44100 ? 30 : cur.rate > 48000 ? 20 : cur.rate >= 16000 ? 10 : 0)
                      + (cur.subframeSize == 2 ? 6 : cur.subframeSize == 3 ? 5 : cur.subframeSize == 4 ? 4 : 0)
                      + (cur.channels <= 2 ? 2 : 0) + (cur.channels == 1 ? 1 : 0);
            if (score > bestScore)
            {
                bestScore = score;
                bestTerminal = terminal;
                *out = cur;
                out->acInterfaceNum = acInterface;
            }
        }
    }
    if (!bestScore) return FALSE;
    mic_follow_path(desc, size, bestTerminal, out);
    if (out->uac2) out->clockId = mic_clock(desc, size, out->clockId);
    return TRUE;
}

/**
 *  장치의 표본을 16비트 스테레오로 바꾸기
 *
 *  입력   : in (const BYTE*) - 장치에서 온 데이터
 *           frames (DWORD) - 프레임 수 (프레임 = 모든 채널의 표본 하나씩)
 *           channels (int) - 채널 수. 1이면 양쪽에 같은 소리, 3 이상이면 앞의 둘만 쓴다
 *           subframe (int) - 표본 하나의 바이트 수 (1은 0~255, 나머지는 부호 있는 수)
 *           gainPercent (int) - 크기 (100 = 그대로)
 *  출력   : out (short*) - 프레임마다 두 표본
 *  반환   : DWORD - 가장 큰 소리 (0~32767)
 *  콜스택 : (태스크) mic_task() → Mic_ToStereo16()
 *  호출하는 곳 : mic_task()
 */
DWORD Mic_ToStereo16(const BYTE* in, DWORD frames, int channels, int subframe, int gainPercent, short* out)
{
    DWORD f, peak = 0;
    for (f = 0; f < frames; f++)
    {
        int c;
        for (c = 0; c < 2; c++)
        {
            const BYTE* q = in + (f * channels + (c < channels ? c : 0)) * subframe;
            // [비트] 가장 높은 두 바이트가 16비트 표본이다. 8비트는 가운데(128)를 0으로 옮겨 넓힌다
            int v = subframe == 1 ? ((int)q[0] - 128) * 256 : (short)(q[subframe - 2] | (q[subframe - 1] << 8));
            DWORD m;
            v = v * gainPercent / 100;
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            out[f * 2 + c] = (short)v;
            m = v < 0 ? (DWORD)(v == -32768 ? 32767 : -v) : (DWORD)v;
            if (m > peak) peak = m;
        }
    }
    return peak;
}

/**
 *  표본 속도 바꾸기 (16비트 스테레오)
 *
 *  기능   : 낮출 때는 한 표본에 들어가는 구간을 평균해 높은 소리가 잡음으로 접히는 것을 줄이고, 높일 때는 두 표본 사이를 잇는다.
 *           이어서 부르면 경계에서 끊기지 않는다
 *  입력   : r (MIC_RESAMPLER*) - 이어지는 상태 (처음에는 0으로 채운다)
 *           in (const short*) - 프레임마다 두 표본
 *           inFrames (int) - 들어온 프레임 수
 *           inRate, outRate (DWORD) - 1초의 표본 수
 *           outCap (int) - out에 들어갈 프레임 수
 *  출력   : r (MIC_RESAMPLER*) - 다음 번의 시작 위치
 *           out (short*) - 바꾼 소리
 *           used (int*) - in에서 다 쓴 프레임 수. 다음에는 그 뒤부터 넘긴다
 *  반환   : int - 만든 프레임 수
 *  콜스택 : Win32 앱의 스레드 wavein_thread() → Mic_Resample()
 *  호출하는 곳 : wavein_thread()
 */
int Mic_Resample(MIC_RESAMPLER* r, const short* in, int inFrames, DWORD inRate, DWORD outRate,
                 short* out, int outCap, int* used)
{
    // [비트] 출력 표본 하나가 입력에서 차지하는 길이. 위 32비트 = 정수, 아래 32비트 = 소수
    QWORD step = ((QWORD)inRate << 32) / outRate;
    int n = 0, drop, c;
    while (n < outCap)
    {
        QWORD end = r->pos + step;
        if (inRate > outRate)
        {
            // [비트] 구간 [pos, end)의 입력을 겹친 길이(1/65536 단위)로 무게를 주어 평균한다
            DWORD a = (DWORD)(r->pos >> 32), b = (DWORD)(end >> 32), i;
            DWORD fa = (DWORD)(r->pos >> 16) & 0xFFFF, fb = (DWORD)(end >> 16) & 0xFFFF;
            if (b >= (DWORD)inFrames) break;
            for (c = 0; c < 2; c++)
            {
                long long sum = 0, weight = 0;
                for (i = a; i <= b; i++)
                {
                    int w = 65536;
                    if (i == a) w -= (int)fa;
                    if (i == b) w -= 65536 - (int)fb;
                    if (w <= 0) continue;
                    sum += (long long)in[i * 2 + c] * w;
                    weight += w;
                }
                out[n * 2 + c] = (short)(weight ? sum / weight : in[a * 2 + c]);
            }
        }
        else
        {
            DWORD a = (DWORD)(r->pos >> 32), fr = (DWORD)(r->pos >> 16) & 0xFFFF;
            if (a >= (DWORD)inFrames) break;
            for (c = 0; c < 2; c++)
            {
                int before = a ? in[(a - 1) * 2 + c] : r->last[c], after = in[a * 2 + c];
                out[n * 2 + c] = (short)(before + (int)(((long long)(after - before) * fr) >> 16));
            }
        }
        r->pos = end;
        n++;
    }
    // [비트] 다 쓴 정수 부분만큼 앞으로 옮긴다
    drop = (int)(r->pos >> 32);
    if (drop > inFrames) drop = inFrames;
    if (drop > 0)
    {
        r->last[0] = in[(drop - 1) * 2];
        r->last[1] = in[(drop - 1) * 2 + 1];
    }
    r->pos -= (QWORD)drop << 32;
    *used = drop;
    return n;
}
