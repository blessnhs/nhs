#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <string>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/dict.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

static const wchar_t* kWndClass = L"JGVideoPlayerProClass";
static const UINT_PTR kUiTimerId = 1;
static const int kCtrlBarH = 52;
static const int kTopBarH = 34;
static const int kMinClientW = 556;   // narrowest window that still shows every button
static const int kTimeInBarW = 770;   // narrower windows show the time in the top bar
static const int kTaskbarH = 32;      // JG OS taskbar at the bottom of the screen
static const int kMaxClientW = 1920;  // largest bitmap the JG OS kernel creates
static const int kMaxClientH = 1200;

// ---------------------------------------------------------------------------
// UTF-8 / UTF-16 helpers (safe against surrogate/Korean characters)
// ---------------------------------------------------------------------------
static std::string WideToUtf8(const std::wstring& ws)
{
    if (ws.empty()) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), &out[0], need, nullptr, nullptr);
    return out;
}

static std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (need <= 0) return {};
    std::wstring out((size_t)need, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &out[0], need);
    return out;
}

static std::wstring ParseFirstFileArg()
{
    const wchar_t* cmd = GetCommandLineW();
    if (!cmd) return {};
    auto skipWs = [&](const wchar_t*& p) {
        while (*p == L' ' || *p == L'\t') p++;
    };
    auto readTok = [&](const wchar_t*& p) -> std::wstring {
        skipWs(p);
        if (!*p) return {};
        std::wstring tok;
        bool inQuotes = false;
        while (*p) {
            if (*p == L'"') {
                inQuotes = !inQuotes;
                p++;
                continue;
            }
            if (!inQuotes && (*p == L' ' || *p == L'\t')) break;
            tok.push_back(*p++);
        }
        return tok;
    };
    const wchar_t* p = cmd;
    readTok(p); // exe path
    std::wstring first = readTok(p);
    // Normalize forward slashes from FileExplorer / command line to backslash
    for (wchar_t& c : first) {
        if (c == L'/') c = L'\\';
    }
    return first;
}

static bool HasMovieExtension(const std::wstring& name)
{
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot + 1);
    for (wchar_t& c : ext) {
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + (L'a' - L'A'));
    }
    return ext == L"mp4" || ext == L"mkv" || ext == L"avi" ||
           ext == L"flv" || ext == L"mov" || ext == L"m4v";
}

static std::wstring FormatTimeMs(int64_t ms)
{
    if (ms < 0) ms = 0;
    int64_t sec = ms / 1000;
    int h = (int)(sec / 3600);
    int m = (int)((sec / 60) % 60);
    int s = (int)(sec % 60);
    wchar_t buf[32];
    if (h > 0) _snwprintf(buf, 31, L"%d:%02d:%02d", h, m, s);
    else _snwprintf(buf, 31, L"%02d:%02d", m, s);
    buf[31] = 0;
    return buf;
}

static int64_t NowMs()
{
    static LARGE_INTEGER freq = {};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER cur;
    QueryPerformanceCounter(&cur);
    return (cur.QuadPart * 1000LL) / (freq.QuadPart > 0 ? freq.QuadPart : 1000);
}

// Largest size with the aspect ratio of the video that fits into the box
static void FitPicture(int srcW, int srcH, int boxW, int boxH, int& outW, int& outH)
{
    double aspect = (double)srcW / (double)srcH;
    outW = boxW;
    outH = (int)((double)outW / aspect);
    if (outH > boxH) {
        outH = boxH;
        outW = (int)((double)outH * aspect);
    }
    outW = std::max(16, (outW & ~1));
    outH = std::max(16, (outH & ~1));
}

// ---------------------------------------------------------------------------
// Custom 64-bit Win32 File AVIOContext (supports >4GB files & magic probing)
// ---------------------------------------------------------------------------
struct Win32FileIo {
    HANDLE hFile = INVALID_HANDLE_VALUE;
    int64_t fileSize = 0;
    int64_t pos = 0;
};

static int IoReadPacket(void* opaque, uint8_t* buf, int bufSize)
{
    Win32FileIo* io = (Win32FileIo*)opaque;
    if (!io || io->hFile == INVALID_HANDLE_VALUE || bufSize <= 0) return AVERROR_EOF;
    DWORD got = 0;
    if (!ReadFile(io->hFile, buf, (DWORD)bufSize, &got, nullptr))
        return AVERROR(EIO);
    if (got == 0) return AVERROR_EOF;
    io->pos += (int64_t)got;
    return (int)got;
}

static int64_t IoSeekPacket(void* opaque, int64_t offset, int whence)
{
    Win32FileIo* io = (Win32FileIo*)opaque;
    if (!io || io->hFile == INVALID_HANDLE_VALUE) return -1;
    if (whence == AVSEEK_SIZE) return io->fileSize;

    DWORD method = FILE_BEGIN;
    if (whence == SEEK_CUR) method = FILE_CURRENT;
    else if (whence == SEEK_END) method = FILE_END;
    else if (whence != SEEK_SET) return -1;

    LARGE_INTEGER dist, newPos;
    dist.QuadPart = offset;
    newPos.QuadPart = 0;
    if (!SetFilePointerEx(io->hFile, dist, &newPos, method))
        return -1;
    io->pos = newPos.QuadPart;
    return io->pos;
}

// ---------------------------------------------------------------------------
// Simple .SMI subtitle loader & lookup
// ---------------------------------------------------------------------------
struct SubCue {
    int64_t startMs = 0;
    std::wstring text;
};

static std::wstring StripSmiTags(const std::string& raw)
{
    std::string clean;
    clean.reserve(raw.size());
    bool inTag = false;
    for (size_t i = 0; i < raw.size(); i++) {
        char c = raw[i];
        if (c == '<') {
            if (_strnicmp(&raw[i], "<br", 3) == 0) clean.push_back('\n');
            inTag = true;
            continue;
        }
        if (c == '>') { inTag = false; continue; }
        if (inTag) continue;
        if (c == '&' && _strnicmp(&raw[i], "&nbsp;", 6) == 0) {
            clean.push_back(' ');
            i += 5;
            continue;
        }
        if (c == '\r' || c == '\n') continue;
        clean.push_back(c);
    }
    while (!clean.empty() && (clean.front() == ' ' || clean.front() == '\n')) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\n')) clean.pop_back();
    return Utf8ToWide(clean);
}

static void LoadCompanionSmi(const std::wstring& videoPath, std::vector<SubCue>& outCues)
{
    outCues.clear();
    size_t dot = videoPath.find_last_of(L'.');
    if (dot == std::wstring::npos) return;
    std::wstring smiPath = videoPath.substr(0, dot) + L".smi";
    HANDLE h = CreateFileW(smiPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 8 * 1024 * 1024) {
        CloseHandle(h);
        return;
    }
    std::string data((size_t)sz.QuadPart, '\0');
    DWORD got = 0;
    ReadFile(h, &data[0], (DWORD)sz.QuadPart, &got, nullptr);
    CloseHandle(h);
    data.resize(got);
    if (data.size() >= 3 && (unsigned char)data[0] == 0xEF &&
        (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF) {
        data.erase(0, 3);
    }

    size_t pos = 0;
    while (pos < data.size()) {
        size_t s = data.find("<SYNC", pos);
        if (s == std::string::npos) s = data.find("<sync", pos);
        if (s == std::string::npos) break;
        size_t eq = data.find('=', s);
        size_t gt = data.find('>', s);
        if (eq == std::string::npos || gt == std::string::npos || eq > gt) { pos = s + 5; continue; }
        int64_t ms = _atoi64(data.c_str() + eq + 1);
        size_t nextSync = data.find("<SYNC", gt + 1);
        size_t nextSyncL = data.find("<sync", gt + 1);
        size_t endBody = std::min(nextSync, nextSyncL);
        if (endBody == std::string::npos) endBody = data.size();
        std::wstring txt = StripSmiTags(data.substr(gt + 1, endBody - (gt + 1)));
        outCues.push_back({ ms, txt });
        pos = endBody;
    }
}

// ---------------------------------------------------------------------------
// Player Engine (FFmpeg decode + GDI frame staging + waveOut ring)
// ---------------------------------------------------------------------------
class VideoPlayerEngine {
public:
    VideoPlayerEngine() {
        InitializeCriticalSection(&m_frameLock);
        InitializeCriticalSection(&m_cmdLock);
    }
    ~VideoPlayerEngine() {
        Stop();
        DeleteCriticalSection(&m_frameLock);
        DeleteCriticalSection(&m_cmdLock);
    }

    bool OpenAndPlay(const std::wstring& path) {
        Stop();
        m_currentPath = path;
        m_stopReq = 0;
        m_paused = 0;
        m_eof = false;
        m_errorMsg.clear();
        m_codecSummary.clear();
        m_durationMs = 0;
        m_positionMs = 0;
        m_srcW = m_srcH = 0;
        m_audioTracks.clear();
        m_activeAudioIdx = 0;
        LoadCompanionSmi(path, m_subCues);

        // Quick probe of existence first
        HANDLE hTest = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hTest == INVALID_HANDLE_VALUE) {
            m_errorMsg = L"Cannot open file: " + path;
            return false;
        }
        CloseHandle(hTest);

        m_thread = CreateThread(nullptr, 0, ThreadEntry, this, 0, nullptr);
        return m_thread != nullptr;
    }

    void Stop() {
        m_stopReq = 1;
        if (m_thread) {
            WaitForSingleObject(m_thread, 5000);
            CloseHandle(m_thread);
            m_thread = nullptr;
        }
        EnterCriticalSection(&m_frameLock);
        m_framePixels.clear();
        m_frameW = m_frameH = 0;
        LeaveCriticalSection(&m_frameLock);
    }

    void TogglePause() {
        m_paused = m_paused ? 0 : 1;
        EnterCriticalSection(&m_cmdLock);
        m_pauseTogglePending = true;
        LeaveCriticalSection(&m_cmdLock);
    }

    void SeekRelativeSeconds(int deltaSec) {
        EnterCriticalSection(&m_cmdLock);
        int64_t cur = m_positionMs;
        int64_t target = std::max<int64_t>(0, cur + (int64_t)deltaSec * 1000LL);
        if (m_durationMs > 0 && target > m_durationMs - 500) target = std::max<int64_t>(0, m_durationMs - 500);
        m_seekTargetMs = target;
        m_seekPending = true;
        LeaveCriticalSection(&m_cmdLock);
    }

    void SeekToFraction(double frac) {
        if (m_durationMs <= 0) return;
        frac = std::max(0.0, std::min(1.0, frac));
        EnterCriticalSection(&m_cmdLock);
        m_seekTargetMs = (int64_t)(frac * (double)m_durationMs);
        m_seekPending = true;
        LeaveCriticalSection(&m_cmdLock);
    }

    void CycleAudioTrack() {
        EnterCriticalSection(&m_cmdLock);
        if (m_audioTracks.size() > 1) {
            m_requestedAudioIdx = (m_activeAudioIdx + 1) % (int)m_audioTracks.size();
            m_audioSwitchPending = true;
        }
        LeaveCriticalSection(&m_cmdLock);
    }

    void AdjustVolume(int delta) {
        int v = m_volume + delta;
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        m_volume = v;
    }

    void SetTargetRenderSize(int w, int h) {
        EnterCriticalSection(&m_cmdLock);
        m_targetCanvasW = std::max(64, w);
        m_targetCanvasH = std::max(64, h);
        LeaveCriticalSection(&m_cmdLock);
    }

    bool HasDirtyFrame() const { return m_frameDirty != 0; }

    bool ConsumeDirtyFrame(std::vector<uint8_t>& outPixels, int& outW, int& outH) {
        if (InterlockedExchange(&m_frameDirty, 0) == 0) return false;
        EnterCriticalSection(&m_frameLock);
        outW = m_frameW;
        outH = m_frameH;
        outPixels = m_framePixels;
        LeaveCriticalSection(&m_frameLock);
        return outW > 0 && outH > 0 && outPixels.size() >= (size_t)outW * outH * 4;
    }

    bool CopyCurrentFrame(std::vector<uint8_t>& outPixels, int& outW, int& outH) {
        EnterCriticalSection(&m_frameLock);
        outW = m_frameW;
        outH = m_frameH;
        outPixels = m_framePixels;
        LeaveCriticalSection(&m_frameLock);
        return outW > 0 && outH > 0 && outPixels.size() >= (size_t)outW * outH * 4;
    }

    std::wstring GetCurrentSubtitle() const {
        if (m_subCues.empty()) return {};
        int64_t t = m_positionMs;
        std::wstring res;
        for (size_t i = 0; i < m_subCues.size(); i++) {
            if (m_subCues[i].startMs <= t) res = m_subCues[i].text;
            else break;
        }
        return res;
    }

    bool IsPlaying() const { return m_thread != nullptr && !m_eof; }
    bool IsPaused() const { return m_paused != 0; }
    int Volume() const { return m_volume; }
    int64_t DurationMs() const { return m_durationMs; }
    int64_t PositionMs() const { return m_positionMs; }
    int SourceW() const { return m_srcW; }
    int SourceH() const { return m_srcH; }
    int AudioTrackCount() const { return (int)m_audioTracks.size(); }
    int ActiveAudioTrack() const { return m_activeAudioIdx; }
    std::wstring ErrorMsg() const { return m_errorMsg; }
    std::wstring CodecSummary() const { return m_codecSummary; }
    std::wstring CurrentPath() const { return m_currentPath; }

private:
    static DWORD WINAPI ThreadEntry(LPVOID param) {
        ((VideoPlayerEngine*)param)->RunDecodeLoop();
        return 0;
    }

    struct AudioTrackInfo {
        int streamIndex = -1;
        std::wstring label;
    };

    static const int kNumWaveBufs = 10;
    static const int kAudioChunkSamples = 2048; // stereo S16 frames (~42ms @ 48kHz)

    struct WaveRing {
        HWAVEOUT hWave = nullptr;
        WAVEHDR hdrs[kNumWaveBufs] = {};
        std::vector<int16_t> bufs[kNumWaveBufs];
        int chunkSamplesQueued[kNumWaveBufs] = {};
        int nextSlot = 0;
        int outRate = 48000;
        int64_t framesPlayed = 0;
        int64_t lastDoneQpcMs = 0;
        bool open = false;
        std::vector<int16_t> accum;

        bool Open(int rate) {
            Close();
            outRate = (rate == 44100 || rate == 48000) ? rate : 48000;
            WAVEFORMATEX wfx = {};
            wfx.wFormatTag = WAVE_FORMAT_PCM;
            wfx.nChannels = 2;
            wfx.nSamplesPerSec = (DWORD)outRate;
            wfx.wBitsPerSample = 16;
            wfx.nBlockAlign = 4;
            wfx.nAvgBytesPerSec = (DWORD)(outRate * 4);
            MMRESULT mr = waveOutOpen(&hWave, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL);
            if (mr != MMSYSERR_NOERROR) {
                hWave = nullptr;
                return false;
            }
            for (int i = 0; i < kNumWaveBufs; i++) {
                bufs[i].resize((size_t)kAudioChunkSamples * 2);
                ZeroMemory(&hdrs[i], sizeof(WAVEHDR));
                chunkSamplesQueued[i] = 0;
            }
            nextSlot = 0;
            framesPlayed = 0;
            lastDoneQpcMs = NowMs();
            accum.clear();
            open = true;
            return true;
        }

        void ReclaimDone() {
            if (!open) return;
            for (int i = 0; i < kNumWaveBufs; i++) {
                if ((hdrs[i].dwFlags & WHDR_PREPARED) && (hdrs[i].dwFlags & WHDR_DONE)) {
                    waveOutUnprepareHeader(hWave, &hdrs[i], sizeof(WAVEHDR));
                    hdrs[i].dwFlags = 0;
                    framesPlayed += chunkSamplesQueued[i];
                    chunkSamplesQueued[i] = 0;
                    lastDoneQpcMs = NowMs();
                }
            }
        }

        void ResetAndFlush() {
            if (!open) return;
            waveOutReset(hWave);
            for (int i = 0; i < kNumWaveBufs; i++) {
                if (hdrs[i].dwFlags & WHDR_PREPARED)
                    waveOutUnprepareHeader(hWave, &hdrs[i], sizeof(WAVEHDR));
                hdrs[i].dwFlags = 0;
                chunkSamplesQueued[i] = 0;
            }
            nextSlot = 0;
            framesPlayed = 0;
            lastDoneQpcMs = NowMs();
            accum.clear();
        }

        void PushSamples(const int16_t* stereoData, int frames, int volumePct, volatile LONG* stopReq) {
            if (!open || frames <= 0) return;
            const size_t oldSz = accum.size();
            accum.resize(oldSz + (size_t)frames * 2);
            if (volumePct >= 100) {
                memcpy(&accum[oldSz], stereoData, (size_t)frames * 2 * sizeof(int16_t));
            } else {
                for (int i = 0; i < frames * 2; i++) {
                    accum[oldSz + (size_t)i] = (int16_t)((stereoData[i] * volumePct) / 100);
                }
            }

            while ((int)accum.size() >= kAudioChunkSamples * 2 && !(*stopReq)) {
                ReclaimDone();
                int slot = nextSlot;
                int waited = 0;
                while ((hdrs[slot].dwFlags & WHDR_PREPARED) && !(hdrs[slot].dwFlags & WHDR_DONE)) {
                    if (*stopReq || waited > 150) break;
                    Sleep(4);
                    waited++;
                    ReclaimDone();
                }
                if (*stopReq || (hdrs[slot].dwFlags & WHDR_PREPARED)) break;

                memcpy(bufs[slot].data(), accum.data(), (size_t)kAudioChunkSamples * 2 * sizeof(int16_t));
                ZeroMemory(&hdrs[slot], sizeof(WAVEHDR));
                hdrs[slot].lpData = (LPSTR)bufs[slot].data();
                hdrs[slot].dwBufferLength = (DWORD)(kAudioChunkSamples * 4);
                if (waveOutPrepareHeader(hWave, &hdrs[slot], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                    chunkSamplesQueued[slot] = kAudioChunkSamples;
                    waveOutWrite(hWave, &hdrs[slot], sizeof(WAVEHDR));
                    nextSlot = (slot + 1) % kNumWaveBufs;
                }
                accum.erase(accum.begin(), accum.begin() + (size_t)kAudioChunkSamples * 2);
            }
        }

        int64_t EstimatedClockMs(int64_t baseMs) {
            if (!open) return baseMs;
            ReclaimDone();
            int64_t playedMs = (framesPlayed * 1000LL) / outRate;
            int64_t extra = NowMs() - lastDoneQpcMs;
            int64_t maxChunkMs = (kAudioChunkSamples * 1000LL) / outRate;
            if (extra > maxChunkMs) extra = maxChunkMs;
            if (extra < 0) extra = 0;
            return baseMs + playedMs + extra;
        }

        void Close() {
            if (hWave) {
                waveOutReset(hWave);
                for (int i = 0; i < kNumWaveBufs; i++) {
                    if (hdrs[i].dwFlags & WHDR_PREPARED)
                        waveOutUnprepareHeader(hWave, &hdrs[i], sizeof(WAVEHDR));
                }
                waveOutClose(hWave);
                hWave = nullptr;
            }
            open = false;
            accum.clear();
        }
    };

    bool OpenAudioStream(AVFormatContext* fmt, int trackIdx, AVCodecContext** outAudCtx,
                         SwrContext** outSwr, WaveRing& ring) {
        if (*outAudCtx) { avcodec_free_context(outAudCtx); }
        if (*outSwr) { swr_free(outSwr); }
        if (trackIdx < 0 || trackIdx >= (int)m_audioTracks.size()) return false;

        int stIdx = m_audioTracks[trackIdx].streamIndex;
        AVStream* st = fmt->streams[stIdx];
        const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
        if (!dec) return false;
        AVCodecContext* ctx = avcodec_alloc_context3(dec);
        if (!ctx) return false;
        if (avcodec_parameters_to_context(ctx, st->codecpar) < 0 || avcodec_open2(ctx, dec, nullptr) < 0) {
            avcodec_free_context(&ctx);
            return false;
        }

        int targetRate = (ctx->sample_rate == 44100 || ctx->sample_rate == 48000) ? ctx->sample_rate : 48000;
        if (!ring.open) ring.Open(targetRate);
        else if (ring.outRate != targetRate) ring.Open(targetRate);

        AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
        AVChannelLayout inLayout = ctx->ch_layout;
        if (inLayout.nb_channels <= 0) av_channel_layout_default(&inLayout, 2);

        SwrContext* swr = nullptr;
        swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_S16, ring.outRate,
                            &inLayout, ctx->sample_fmt, ctx->sample_rate > 0 ? ctx->sample_rate : 48000,
                            0, nullptr);
        if (!swr || swr_init(swr) < 0) {
            if (swr) swr_free(&swr);
            avcodec_free_context(&ctx);
            return false;
        }

        *outAudCtx = ctx;
        *outSwr = swr;
        m_activeAudioIdx = trackIdx;
        return true;
    }

    void RunDecodeLoop() {
        Win32FileIo io{};
        io.hFile = CreateFileW(m_currentPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (io.hFile == INVALID_HANDLE_VALUE) {
            m_errorMsg = L"Failed to open file";
            m_eof = true;
            return;
        }
        LARGE_INTEGER fsz{};
        GetFileSizeEx(io.hFile, &fsz);
        io.fileSize = fsz.QuadPart;

        const int kAvioBufSize = 262144;
        uint8_t* avioBuf = (uint8_t*)av_malloc(kAvioBufSize);
        AVIOContext* avioCtx = avio_alloc_context(avioBuf, kAvioBufSize, 0, &io,
                                                  IoReadPacket, nullptr, IoSeekPacket);
        AVFormatContext* fmt = avformat_alloc_context();
        fmt->pb = avioCtx;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

        std::string pathUtf8 = WideToUtf8(m_currentPath);
        if (avformat_open_input(&fmt, pathUtf8.c_str(), nullptr, nullptr) < 0) {
            m_errorMsg = L"Unsupported or corrupt container";
            avformat_free_context(fmt);
            avio_context_free(&avioCtx);
            CloseHandle(io.hFile);
            m_eof = true;
            return;
        }
        if (avformat_find_stream_info(fmt, nullptr) < 0) {
            m_errorMsg = L"No playable streams found";
            avformat_close_input(&fmt);
            avio_context_free(&avioCtx);
            CloseHandle(io.hFile);
            m_eof = true;
            return;
        }

        int vidIdx = -1;
        for (unsigned i = 0; i < fmt->nb_streams; i++) {
            AVMediaType t = fmt->streams[i]->codecpar->codec_type;
            if (t == AVMEDIA_TYPE_VIDEO && vidIdx < 0 &&
                !(fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
                vidIdx = (int)i;
            } else if (t == AVMEDIA_TYPE_AUDIO) {
                AVDictionaryEntry* lang = av_dict_get(fmt->streams[i]->metadata, "language", nullptr, 0);
                const char* cname = avcodec_get_name(fmt->streams[i]->codecpar->codec_id);
                wchar_t lbl[64];
                _snwprintf(lbl, 63, L"T%d %S%s%S",
                           (int)m_audioTracks.size() + 1,
                           cname ? cname : "aud",
                           lang ? L":" : L"",
                           lang ? lang->value : "");
                lbl[63] = 0;
                m_audioTracks.push_back({ (int)i, lbl });
            }
        }

        AVCodecContext* vidCtx = nullptr;
        if (vidIdx >= 0) {
            AVStream* vst = fmt->streams[vidIdx];
            const AVCodec* vdec = avcodec_find_decoder(vst->codecpar->codec_id);
            if (vdec) {
                vidCtx = avcodec_alloc_context3(vdec);
                avcodec_parameters_to_context(vidCtx, vst->codecpar);
                SYSTEM_INFO si{};
                GetSystemInfo(&si);
                int cores = (int)si.dwNumberOfProcessors;
                vidCtx->thread_count = std::max(1, std::min(cores, 4));
                vidCtx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
                if (avcodec_open2(vidCtx, vdec, nullptr) < 0) {
                    avcodec_free_context(&vidCtx);
                    vidIdx = -1;
                }
            } else {
                vidIdx = -1;
            }
        }

        WaveRing ring;
        AVCodecContext* audCtx = nullptr;
        SwrContext* swr = nullptr;
        if (!m_audioTracks.empty()) {
            OpenAudioStream(fmt, 0, &audCtx, &swr, ring);
        }

        if (vidIdx < 0 && !audCtx) {
            m_errorMsg = L"No supported video/audio codec found";
            if (fmt) avformat_close_input(&fmt);
            avio_context_free(&avioCtx);
            CloseHandle(io.hFile);
            m_eof = true;
            return;
        }

        if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
            m_durationMs = (fmt->duration * 1000LL) / AV_TIME_BASE;
        else if (vidIdx >= 0 && fmt->streams[vidIdx]->duration != AV_NOPTS_VALUE)
            m_durationMs = av_rescale_q(fmt->streams[vidIdx]->duration, fmt->streams[vidIdx]->time_base, {1, 1000});

        wchar_t summary[128] = {};
        const char* vname = vidCtx ? avcodec_get_name(vidCtx->codec_id) : "none";
        const char* aname = audCtx ? avcodec_get_name(audCtx->codec_id) : "none";
        _snwprintf(summary, 127, L"%S %dx%d | %S (%d tracks)",
                   vname ? vname : "vid",
                   vidCtx ? vidCtx->width : 0, vidCtx ? vidCtx->height : 0,
                   aname ? aname : "none", (int)m_audioTracks.size());
        m_codecSummary = summary;

        AVPacket* pkt = av_packet_alloc();
        AVFrame* vframe = av_frame_alloc();
        AVFrame* aframe = av_frame_alloc();
        SwsContext* sws = nullptr;
        std::vector<uint8_t> swsStage;
        std::vector<int16_t> swrScratch;

        int64_t clockBaseMs = 0;
        int64_t wallStartMs = NowMs();
        bool clockStarted = false;
        bool renderedAny = false;
        int dropStreak = 0;
        int curAudStream = (!m_audioTracks.empty() && audCtx) ? m_audioTracks[m_activeAudioIdx].streamIndex : -1;

        while (!m_stopReq) {
            // Handle pause / seek / audio track switch requests
            bool doSeek = false;
            int64_t seekMs = 0;
            bool doAudSwitch = false;
            int newAudIdx = m_activeAudioIdx;
            bool doPauseToggle = false;
            int targetW = 960, targetH = 540;

            EnterCriticalSection(&m_cmdLock);
            if (m_seekPending) { doSeek = true; seekMs = m_seekTargetMs; m_seekPending = false; }
            if (m_audioSwitchPending) { doAudSwitch = true; newAudIdx = m_requestedAudioIdx; m_audioSwitchPending = false; }
            if (m_pauseTogglePending) { doPauseToggle = true; m_pauseTogglePending = false; }
            targetW = m_targetCanvasW;
            targetH = m_targetCanvasH;
            LeaveCriticalSection(&m_cmdLock);

            if (doPauseToggle) {
                if (ring.open) {
                    if (m_paused) waveOutPause(ring.hWave);
                    else waveOutRestart(ring.hWave);
                }
                if (!m_paused && clockStarted) {
                    wallStartMs = NowMs() - (m_positionMs - clockBaseMs);
                }
            }

            if (m_paused && !doSeek && !doAudSwitch) {
                Sleep(15);
                continue;
            }

            if (doAudSwitch) {
                ring.ResetAndFlush();
                if (OpenAudioStream(fmt, newAudIdx, &audCtx, &swr, ring)) {
                    curAudStream = m_audioTracks[newAudIdx].streamIndex;
                    clockBaseMs = m_positionMs;
                    wallStartMs = NowMs();
                }
            }

            if (doSeek) {
                int64_t tsUs = seekMs * 1000LL;
                av_seek_frame(fmt, -1, tsUs, AVSEEK_FLAG_BACKWARD);
                if (vidCtx) avcodec_flush_buffers(vidCtx);
                if (audCtx) avcodec_flush_buffers(audCtx);
                ring.ResetAndFlush();
                clockBaseMs = seekMs;
                wallStartMs = NowMs();
                clockStarted = true;
                m_positionMs = seekMs;
            }

            int ret = av_read_frame(fmt, pkt);
            if (ret < 0) {
                // Flush decoders briefly at EOF
                if (vidCtx) avcodec_send_packet(vidCtx, nullptr);
                break;
            }

            if (pkt->stream_index == curAudStream && audCtx && swr) {
                if (avcodec_send_packet(audCtx, pkt) >= 0) {
                    while (avcodec_receive_frame(audCtx, aframe) >= 0 && !m_stopReq) {
                        if (!clockStarted) {
                            int64_t apts = (aframe->pts != AV_NOPTS_VALUE)
                                ? av_rescale_q(aframe->pts, fmt->streams[curAudStream]->time_base, {1, 1000})
                                : 0;
                            clockBaseMs = std::max<int64_t>(0, apts);
                            wallStartMs = NowMs();
                            clockStarted = true;
                        }
                        int outSamples = (int)av_rescale_rnd(
                            swr_get_delay(swr, audCtx->sample_rate > 0 ? audCtx->sample_rate : 48000) + aframe->nb_samples,
                            ring.outRate,
                            audCtx->sample_rate > 0 ? audCtx->sample_rate : 48000,
                            AV_ROUND_UP);
                        if (outSamples > 0) {
                            swrScratch.resize((size_t)outSamples * 2);
                            uint8_t* outPtr[1] = { (uint8_t*)swrScratch.data() };
                            int conv = swr_convert(swr, outPtr, outSamples,
                                                   (const uint8_t**)aframe->extended_data, aframe->nb_samples);
                            if (conv > 0) {
                                // Only queue audio when not more than ~400ms ahead of playback clock
                                int64_t apts = (aframe->pts != AV_NOPTS_VALUE)
                                    ? av_rescale_q(aframe->pts, fmt->streams[curAudStream]->time_base, {1, 1000})
                                    : (clockBaseMs + (NowMs() - wallStartMs));
                                int64_t curWall = clockBaseMs + (NowMs() - wallStartMs);
                                if (apts >= curWall - 250) {
                                    ring.PushSamples(swrScratch.data(), conv, m_volume, &m_stopReq);
                                }
                            }
                        }
                        av_frame_unref(aframe);
                    }
                }
            } else if (pkt->stream_index == vidIdx && vidCtx) {
                if (avcodec_send_packet(vidCtx, pkt) >= 0) {
                    while (avcodec_receive_frame(vidCtx, vframe) >= 0 && !m_stopReq) {
                        int64_t vpts = (vframe->best_effort_timestamp != AV_NOPTS_VALUE)
                            ? av_rescale_q(vframe->best_effort_timestamp, fmt->streams[vidIdx]->time_base, {1, 1000})
                            : m_positionMs + 33;
                        if (!clockStarted) {
                            clockBaseMs = std::max<int64_t>(0, vpts);
                            wallStartMs = NowMs();
                            clockStarted = true;
                        }

                        // Real-time QPC master clock (safe whether audio DMA signals WHDR_DONE synchronously or not)
                        int64_t curClock = clockBaseMs + (NowMs() - wallStartMs);
                        m_positionMs = std::max<int64_t>(0, vpts);

                        int64_t diff = vpts - curClock;
                        if (diff > 5 && diff < 2500) {
                            while (!m_stopReq && !m_paused && !m_seekPending) {
                                curClock = clockBaseMs + (NowMs() - wallStartMs);
                                if (vpts - curClock <= 3) break;
                                Sleep(4);
                            }
                        }

                        // Always render first frame & periodic frames even under slow software emulation
                        bool shouldRender = !renderedAny || (diff >= -250) || (dropStreak >= 2);
                        if (shouldRender && vframe->width > 0 && vframe->height > 0) {
                            int dstW = 0, dstH = 0;
                            FitPicture(vframe->width, vframe->height, targetW, targetH, dstW, dstH);
                            m_srcW = vframe->width;
                            m_srcH = vframe->height;

                            sws = sws_getCachedContext(sws,
                                                       vframe->width, vframe->height, (AVPixelFormat)vframe->format,
                                                       dstW, dstH, AV_PIX_FMT_BGRA,
                                                       SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
                            if (sws) {
                                swsStage.resize((size_t)dstW * (size_t)dstH * 4);
                                uint8_t* dstSlice[1] = { swsStage.data() };
                                int dstStride[1] = { dstW * 4 };
                                sws_scale(sws, vframe->data, vframe->linesize, 0, vframe->height,
                                          dstSlice, dstStride);

                                EnterCriticalSection(&m_frameLock);
                                m_frameW = dstW;
                                m_frameH = dstH;
                                m_framePixels.swap(swsStage);
                                LeaveCriticalSection(&m_frameLock);
                                InterlockedExchange(&m_frameDirty, 1);
                                renderedAny = true;
                                dropStreak = 0;
                                Sleep(1);
                            }
                        } else {
                            dropStreak++;
                        }
                        av_frame_unref(vframe);
                    }
                }
            }
            av_packet_unref(pkt);
        }

        if (sws) sws_freeContext(sws);
        av_frame_free(&vframe);
        av_frame_free(&aframe);
        av_packet_free(&pkt);
        ring.Close();
        if (swr) swr_free(&swr);
        if (audCtx) avcodec_free_context(&audCtx);
        if (vidCtx) avcodec_free_context(&vidCtx);
        avformat_close_input(&fmt);
        avio_context_free(&avioCtx);
        CloseHandle(io.hFile);
        m_eof = true;
    }

    CRITICAL_SECTION m_frameLock;
    CRITICAL_SECTION m_cmdLock;
    HANDLE m_thread = nullptr;
    volatile LONG m_stopReq = 0;
    volatile LONG m_paused = 0;
    volatile LONG m_frameDirty = 0;
    bool m_eof = false;

    std::wstring m_currentPath;
    std::wstring m_errorMsg;
    std::wstring m_codecSummary;
    std::vector<SubCue> m_subCues;
    std::vector<AudioTrackInfo> m_audioTracks;

    std::vector<uint8_t> m_framePixels;
    int m_frameW = 0;
    int m_frameH = 0;
    volatile int m_srcW = 0; // size of the video itself
    volatile int m_srcH = 0;

    int m_activeAudioIdx = 0;
    int m_volume = 100;
    int64_t m_durationMs = 0;
    int64_t m_positionMs = 0;

    bool m_seekPending = false;
    int64_t m_seekTargetMs = 0;
    bool m_audioSwitchPending = false;
    int m_requestedAudioIdx = 0;
    bool m_pauseTogglePending = false;
    int m_targetCanvasW = 1080;
    int m_targetCanvasH = 600;
};

// ---------------------------------------------------------------------------
// In-App Drive & Korean Folder/Movie Picker + Player Window UI
// ---------------------------------------------------------------------------
struct BrowserItem {
    std::wstring name;
    std::wstring fullPath;
    bool isDir = false;
    int64_t sizeBytes = 0;
};

struct AppState {
    HWND hwnd = nullptr;
    VideoPlayerEngine engine;
    bool browserMode = true;
    bool isFullscreen = false;
    RECT savedRect = { 80, 40, 1200, 740 };

    std::wstring curDir;
    std::vector<BrowserItem> items;
    int selectedIdx = 0;
    int scrollIdx = 0;

    // Backbuffer DIB for flicker-free GDI painting
    HDC backDC = nullptr;
    HBITMAP backBmp = nullptr;
    uint8_t* backBits = nullptr;
    int backW = 0;
    int backH = 0;
    HFONT uiFont = nullptr;
    HFONT subFont = nullptr;

    std::vector<uint8_t> cachedVideoFrame;
    int cachedVidW = 0;
    int cachedVidH = 0;

    // cachedVideoFrame stretched to the current window size
    std::vector<uint8_t> scaledFrame;
    int scaledW = 0;
    int scaledH = 0;
    SwsContext* scaler = nullptr;

    // Full screen: the control bar is shown over the video until this time
    int64_t barUntilMs = 0;
    bool barPainted = false;
};

static AppState g_app;

static void PopulateBrowser(AppState& app, const std::wstring& dir)
{
    app.items.clear();
    app.selectedIdx = 0;
    app.scrollIdx = 0;
    app.curDir = dir;

    if (dir.empty()) {
        // Drive root picker
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; i++) {
            if (mask & (1u << i)) {
                wchar_t drv[4] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
                app.items.push_back({ std::wstring(drv), std::wstring(drv), true, 0 });
            }
        }
        return;
    }

    app.items.push_back({ L".. (Parent)", L"", true, 0 });

    std::wstring pat = dir;
    if (pat.back() != L'\\' && pat.back() != L'/') pat.push_back(L'\\');
    std::wstring baseDir = pat;
    pat += L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pat.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        std::vector<BrowserItem> dirs, files;
        do {
            std::wstring nm = fd.cFileName;
            if (nm == L"." || nm == L"..") continue;
            bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (isDir) {
                dirs.push_back({ nm, baseDir + nm, true, 0 });
            } else if (HasMovieExtension(nm)) {
                int64_t sz = ((int64_t)fd.nFileSizeHigh << 32) | (int64_t)fd.nFileSizeLow;
                files.push_back({ nm, baseDir + nm, false, sz });
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);

        auto cmp = [](const BrowserItem& a, const BrowserItem& b) { return a.name < b.name; };
        std::sort(dirs.begin(), dirs.end(), cmp);
        std::sort(files.begin(), files.end(), cmp);
        for (const auto& d : dirs) app.items.push_back(d);
        for (const auto& f : files) app.items.push_back(f);
    }
}

static void EnsureBackbuffer(AppState& app, HDC refDC, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    if (app.backDC && app.backW == w && app.backH == h) return;
    if (app.backBmp) { DeleteObject(app.backBmp); app.backBmp = nullptr; }
    if (!app.backDC) app.backDC = CreateCompatibleDC(refDC);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    app.backBits = nullptr;
    app.backBmp = CreateDIBSection(refDC, &bmi, DIB_RGB_COLORS, (void**)&app.backBits, nullptr, 0);
    if (app.backBmp) SelectObject(app.backDC, app.backBmp);
    app.backW = w;
    app.backH = h;
}

static void DrawSolidBox(HDC hdc, int x, int y, int w, int h, COLORREF col)
{
    HBRUSH br = CreateSolidBrush(col);
    RECT rc = { x, y, x + w, y + h };
    FillRect(hdc, &rc, br);
    DeleteObject(br);
}

static void DrawBtn(HDC hdc, int x, int y, int w, int h, const wchar_t* label, COLORREF bg)
{
    DrawSolidBox(hdc, x, y, w, h, bg);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(240, 245, 255));
    RECT rc = { x, y, x + w, y + h };
    DrawTextW(hdc, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// Tells the decoder how large the picture has to be in the current window
static void UpdateVideoArea(AppState& app)
{
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    int bars = app.isFullscreen ? 0 : kTopBarH + kCtrlBarH;
    app.engine.SetTargetRenderSize(rc.right - rc.left, (int)(rc.bottom - rc.top) - bars);
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

static void ActivateSelectedBrowserItem(AppState& app)
{
    if (app.selectedIdx < 0 || app.selectedIdx >= (int)app.items.size()) return;
    const BrowserItem& it = app.items[app.selectedIdx];
    if (it.isDir) {
        if (it.fullPath.empty()) {
            // Go up one level
            std::wstring p = app.curDir;
            while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
            size_t sl = p.find_last_of(L"\\/");
            if (sl == std::wstring::npos || p.size() <= 2) PopulateBrowser(app, L"");
            else PopulateBrowser(app, p.substr(0, sl + 1));
        } else {
            PopulateBrowser(app, it.fullPath);
        }
        InvalidateRect(app.hwnd, nullptr, FALSE);
    } else {
        app.browserMode = false;
        UpdateVideoArea(app);
        app.engine.OpenAndPlay(it.fullPath);
        SetWindowTextW(app.hwnd, (L"JG Video Player - " + it.name).c_str());
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }
}

// JG OS centres a window when it is resized and sends no WM_SIZE, so the position is
// set in a second call and the video area is updated here.
static bool PlaceWindow(AppState& app, int x, int y, int w, int h)
{
    SetWindowPos(app.hwnd, HWND_TOP, 0, 0, w, h, SWP_NOMOVE | SWP_SHOWWINDOW);
    RECT rc{};
    GetWindowRect(app.hwnd, &rc);
    bool resized = rc.right - rc.left == w && rc.bottom - rc.top == h;
    if (resized) SetWindowPos(app.hwnd, HWND_TOP, x, y, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    UpdateVideoArea(app);
    return resized;
}

static void GetFrameSize(HWND hwnd, int& frameW, int& frameH)
{
    RECT wr{}, cr{};
    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    frameW = (int)((wr.right - wr.left) - (cr.right - cr.left));
    frameH = (int)((wr.bottom - wr.top) - (cr.bottom - cr.top));
}

// GetWindowRect does not follow a window that was dragged in JG OS, ClientToScreen does
static RECT GetPlace(HWND hwnd)
{
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    int frameW = 0, frameH = 0;
    GetFrameSize(hwnd, frameW, frameH);
    POINT pt{ 0, 0 };
    ClientToScreen(hwnd, &pt);
    int x = pt.x - frameW / 2, y = pt.y - (frameH - 2);
    return { x, y, x + (rc.right - rc.left), y + (rc.bottom - rc.top) };
}

static bool ControlBarVisible(const AppState& app)
{
    return !app.isFullscreen || NowMs() < app.barUntilMs;
}

static void ShowControlBar(AppState& app)
{
    app.barUntilMs = NowMs() + 3000;
    if (!app.barPainted) InvalidateRect(app.hwnd, nullptr, FALSE);
}

static void ToggleFullscreen(AppState& app)
{
    if (!app.isFullscreen) {
        app.savedRect = GetPlace(app.hwnd);
        int cw = std::min(GetSystemMetrics(SM_CXSCREEN), kMaxClientW);
        int ch = std::min(GetSystemMetrics(SM_CYSCREEN), kMaxClientH);
        int frameW = 0, frameH = 0;
        GetFrameSize(app.hwnd, frameW, frameH);
        app.isFullscreen = true;
        ShowControlBar(app);
        // The title bar goes above the top edge of the screen (the frame is 2 pixels at the bottom)
        if (!PlaceWindow(app, 0, -(frameH - 2), cw + frameW, ch + frameH)) {
            app.isFullscreen = false;
            UpdateVideoArea(app);
        }
    } else {
        app.isFullscreen = false;
        PlaceWindow(app, app.savedRect.left, app.savedRect.top,
                    app.savedRect.right - app.savedRect.left,
                    app.savedRect.bottom - app.savedRect.top);
    }
}

// One step larger or smaller. The window takes the shape of the video, so the picture grows with it.
static void StepWindowSize(AppState& app, bool larger)
{
    if (app.isFullscreen) {
        if (!larger) ToggleFullscreen(app);
        return;
    }
    RECT rc{};
    GetClientRect(app.hwnd, &rc);
    int frameW = 0, frameH = 0;
    GetFrameSize(app.hwnd, frameW, frameH);
    const int bars = kTopBarH + kCtrlBarH;
    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN) - kTaskbarH;
    const int maxW = std::min(sw - frameW, kMaxClientW);
    const int maxH = std::min(sh - frameH, kMaxClientH);
    int srcW = app.engine.SourceW(), srcH = app.engine.SourceH();
    if (srcW <= 0 || srcH <= 0) { srcW = 16; srcH = 9; }

    int picW = 0, picH = 0;
    FitPicture(srcW, srcH, rc.right - rc.left, std::max(64, (int)(rc.bottom - rc.top) - bars), picW, picH);
    const int minPicW = std::min(kMinClientW, kMinClientW * srcW / srcH);
    int boxW = larger ? picW * 5 / 4 : picW * 4 / 5;
    boxW = std::min(std::max(boxW, minPicW), maxW);
    FitPicture(srcW, srcH, boxW, maxH - bars, picW, picH);

    int w = std::min(std::max(picW, kMinClientW), maxW) + frameW;
    int h = picH + bars + frameH;
    RECT cur = GetPlace(app.hwnd);
    int curW = cur.right - cur.left, curH = cur.bottom - cur.top;
    if (w == curW && h == curH) return;
    // Keep the middle of the window where it is, inside the screen
    int x = std::max(0, std::min((int)cur.left + (curW - w) / 2, sw - w));
    int y = std::max(0, std::min((int)cur.top + (curH - h) / 2, sh - h));
    PlaceWindow(app, x, y, w, h);
}

static void PaintPlayer(AppState& app, HDC hdc, int cw, int ch)
{
    EnsureBackbuffer(app, hdc, cw, ch);
    if (!app.backDC || !app.backBits) return;

    HDC bdc = app.backDC;
    if (app.uiFont) SelectObject(bdc, app.uiFont);
    DrawSolidBox(bdc, 0, 0, cw, ch, RGB(14, 18, 26));

    if (app.browserMode) {
        DrawSolidBox(bdc, 0, 0, cw, 44, RGB(24, 32, 48));
        SetBkMode(bdc, TRANSPARENT);
        SetTextColor(bdc, RGB(240, 245, 255));
        RECT hdr = { 14, 6, cw - 120, 38 };
        std::wstring title = L"JG Video Player (MP4 / MKV / AVI / FLV | H.264 / HEVC / Xvid)  -  " +
                             (app.curDir.empty() ? L"Drives" : app.curDir);
        DrawTextW(bdc, title.c_str(), -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (app.engine.IsPlaying()) {
            DrawBtn(bdc, cw - 112, 8, 98, 28, L"Back to Video", RGB(48, 108, 200));
        }

        const int rowH = 30;
        const int listY = 52;
        const int visRows = std::max(1, (ch - listY - 36) / rowH);
        if (app.selectedIdx < app.scrollIdx) app.scrollIdx = app.selectedIdx;
        if (app.selectedIdx >= app.scrollIdx + visRows) app.scrollIdx = app.selectedIdx - visRows + 1;

        for (int r = 0; r < visRows; r++) {
            int idx = app.scrollIdx + r;
            if (idx >= (int)app.items.size()) break;
            const auto& it = app.items[idx];
            int y = listY + r * rowH;
            COLORREF rowBg = (idx == app.selectedIdx) ? RGB(42, 88, 168)
                           : ((r & 1) ? RGB(20, 25, 36) : RGB(16, 20, 30));
            DrawSolidBox(bdc, 12, y, cw - 24, rowH - 2, rowBg);
            SetTextColor(bdc, it.isDir ? RGB(255, 215, 110) : RGB(225, 240, 255));
            wchar_t szStr[48] = {};
            if (it.isDir) wcscpy(szStr, L"[DIR]");
            else if (it.sizeBytes >= (1024LL * 1024 * 1024))
                _snwprintf(szStr, 47, L"%.2f GB", (double)it.sizeBytes / (1024.0 * 1024.0 * 1024.0));
            else
                _snwprintf(szStr, 47, L"%lld MB", (long long)std::max<int64_t>(1, it.sizeBytes / (1024 * 1024)));

            RECT rName = { 22, y, cw - 130, y + rowH - 2 };
            RECT rSize = { cw - 125, y, cw - 20, y + rowH - 2 };
            std::wstring disp = it.isDir ? (L"[+] " + it.name) : it.name;
            DrawTextW(bdc, disp.c_str(), -1, &rName, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(bdc, RGB(170, 185, 210));
            DrawTextW(bdc, szStr, -1, &rSize, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }

        DrawSolidBox(bdc, 0, ch - 28, cw, 28, RGB(22, 28, 40));
        SetTextColor(bdc, RGB(165, 180, 205));
        RECT rFoot = { 14, ch - 28, cw - 14, ch };
        DrawTextW(bdc, L"Enter/Click: Open   Backspace: Up   Space: Play/Pause   +/-: Window Size   F11: Fullscreen", -1, &rFoot, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        BitBlt(hdc, 0, 0, cw, ch, bdc, 0, 0, SRCCOPY);
        return;
    }

    // Video view
    const int videoTop = app.isFullscreen ? 0 : kTopBarH;
    const int ctrlH = app.isFullscreen ? 0 : kCtrlBarH;
    const int viewH = std::max(64, ch - videoTop - ctrlH);

    // Top bar
    if (!app.isFullscreen) {
        DrawSolidBox(bdc, 0, 0, cw, kTopBarH, RGB(22, 28, 40));
        SetBkMode(bdc, TRANSPARENT);
        SetTextColor(bdc, RGB(215, 225, 240));
        RECT tr = { 12, 0, cw - 12, kTopBarH };
        std::wstring topText = app.engine.CodecSummary();
        if (!app.engine.ErrorMsg().empty()) topText = app.engine.ErrorMsg();
        else if (topText.empty()) topText = L"Loading stream...";
        DrawTextW(bdc, topText.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    // Blit latest decoded video frame centered into backbuffer
    std::vector<uint8_t> newPx;
    int nw = 0, nh = 0;
    const bool newFrame = app.engine.ConsumeDirtyFrame(newPx, nw, nh);
    if (newFrame) {
        app.cachedVideoFrame.swap(newPx);
        app.cachedVidW = nw;
        app.cachedVidH = nh;
    }
    if (!app.cachedVideoFrame.empty() && app.cachedVidW > 0 && app.cachedVidH > 0) {
        const std::vector<uint8_t>* picture = &app.cachedVideoFrame;
        int picW = app.cachedVidW, picH = app.cachedVidH;
        int fitW = picW, fitH = picH;
        if (app.engine.SourceW() > 0 && app.engine.SourceH() > 0)
            FitPicture(app.engine.SourceW(), app.engine.SourceH(), std::max(64, cw), viewH, fitW, fitH);
        if (fitW != picW || fitH != picH) {
            // The window size changed and no frame of the new size has arrived (paused or finished)
            if (newFrame || app.scaledW != fitW || app.scaledH != fitH) {
                app.scaler = sws_getCachedContext(app.scaler, picW, picH, AV_PIX_FMT_BGRA,
                                                  fitW, fitH, AV_PIX_FMT_BGRA,
                                                  SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
                app.scaledW = app.scaledH = 0;
                if (app.scaler) {
                    app.scaledFrame.resize((size_t)fitW * fitH * 4);
                    const uint8_t* src[1] = { app.cachedVideoFrame.data() };
                    uint8_t* dst[1] = { app.scaledFrame.data() };
                    int srcStride[1] = { picW * 4 };
                    int dstStride[1] = { fitW * 4 };
                    sws_scale(app.scaler, src, srcStride, 0, picH, dst, dstStride);
                    app.scaledW = fitW;
                    app.scaledH = fitH;
                }
            }
            if (app.scaledW == fitW && app.scaledH == fitH) {
                picture = &app.scaledFrame;
                picW = fitW;
                picH = fitH;
            }
        }
        int dstX = (cw - picW) / 2;
        int dstY = videoTop + (viewH - picH) / 2;
        int copyW = std::min(picW, cw - std::max(0, dstX));
        int srcX = dstX < 0 ? -dstX : 0;
        if (dstX < 0) { copyW = std::min(cw, picW - srcX); dstX = 0; }
        for (int row = 0; row < picH; row++) {
            int dy = dstY + row;
            if (dy < videoTop || dy >= videoTop + viewH) continue;
            if (copyW > 0) {
                const uint8_t* srcRow = picture->data() + ((size_t)row * picW + srcX) * 4;
                uint8_t* dstRow = app.backBits + ((size_t)dy * cw + dstX) * 4;
                memcpy(dstRow, srcRow, (size_t)copyW * 4);
            }
        }
    }

    // Subtitle overlay if .smi present
    std::wstring sub = app.engine.GetCurrentSubtitle();
    if (!sub.empty()) {
        if (app.subFont) SelectObject(bdc, app.subFont);
        SetBkMode(bdc, TRANSPARENT);
        RECT sShadow = { 22, videoTop + viewH - 68, cw - 18, videoTop + viewH - 8 };
        SetTextColor(bdc, RGB(0, 0, 0));
        DrawTextW(bdc, sub.c_str(), -1, &sShadow, DT_CENTER | DT_BOTTOM | DT_WORDBREAK);
        RECT sMain = { 20, videoTop + viewH - 70, cw - 20, videoTop + viewH - 10 };
        SetTextColor(bdc, RGB(255, 248, 170));
        DrawTextW(bdc, sub.c_str(), -1, &sMain, DT_CENTER | DT_BOTTOM | DT_WORDBREAK);
        if (app.uiFont) SelectObject(bdc, app.uiFont);
    }

    // Bottom controls bar
    app.barPainted = ControlBarVisible(app);
    if (app.barPainted) {
        int by = ch - kCtrlBarH;
        DrawSolidBox(bdc, 0, by, cw, kCtrlBarH, RGB(22, 28, 40));

        // Seek bar
        int barX = 12, barY = by + 6, barW = cw - 24, barH = 8;
        DrawSolidBox(bdc, barX, barY, barW, barH, RGB(50, 62, 82));
        int64_t dur = app.engine.DurationMs();
        int64_t pos = app.engine.PositionMs();
        if (dur > 0 && pos > 0) {
            int fillW = (int)std::min<int64_t>(barW, (pos * barW) / dur);
            DrawSolidBox(bdc, barX, barY, fillW, barH, RGB(65, 165, 255));
        }

        int btnY = by + 18, btnH = 28;
        DrawBtn(bdc, 12,  btnY, 64, btnH, app.engine.IsPaused() ? L"Play" : L"Pause", RGB(48, 112, 210));
        DrawBtn(bdc, 82,  btnY, 54, btnH, L"<< 10s", RGB(44, 56, 78));
        DrawBtn(bdc, 142, btnY, 54, btnH, L"10s >>", RGB(44, 56, 78));
        DrawBtn(bdc, 202, btnY, 58, btnH, L"Open", RGB(44, 56, 78));

        wchar_t audLbl[32];
        _snwprintf(audLbl, 31, L"Aud %d/%d",
                   app.engine.AudioTrackCount() > 0 ? app.engine.ActiveAudioTrack() + 1 : 0,
                   app.engine.AudioTrackCount());
        DrawBtn(bdc, 266, btnY, 76, btnH, audLbl, RGB(44, 56, 78));
        DrawBtn(bdc, 348, btnY, 58, btnH, L"Size -", RGB(44, 56, 78));
        DrawBtn(bdc, 412, btnY, 58, btnH, L"Size +", RGB(44, 56, 78));
        DrawBtn(bdc, 476, btnY, 64, btnH, app.isFullscreen ? L"Window" : L"Full", RGB(44, 56, 78));

        wchar_t timeBuf[64];
        _snwprintf(timeBuf, 63, L"%s / %s  (Vol %d%%)",
                   FormatTimeMs(pos).c_str(), FormatTimeMs(dur).c_str(), app.engine.Volume());
        SetTextColor(bdc, RGB(210, 225, 245));
        RECT tr = { 546, btnY, cw - 12, btnY + btnH };
        if (cw < kTimeInBarW) tr = { cw - 222, 0, cw - 12, kTopBarH };
        DrawTextW(bdc, timeBuf, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    BitBlt(hdc, 0, 0, cw, ch, bdc, 0, 0, SRCCOPY);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, kUiTimerId, 50, nullptr);
        return 0;

    case WM_SIZE:
        UpdateVideoArea(g_app);
        return 0;

    case WM_MOUSEMOVE:
        if (g_app.isFullscreen && !g_app.browserMode) ShowControlBar(g_app);
        return 0;

    case WM_TIMER:
        if (wp == kUiTimerId && !g_app.browserMode) {
            static int64_t s_lastSec = -1;
            int64_t curSec = g_app.engine.PositionMs() / 1000;
            if (g_app.engine.HasDirtyFrame() || curSec != s_lastSec ||
                g_app.barPainted != ControlBarVisible(g_app)) {
                s_lastSec = curSec;
                HDC hdc = GetDC(hwnd);
                if (hdc) {
                    RECT rc{};
                    GetClientRect(hwnd, &rc);
                    PaintPlayer(g_app, hdc, rc.right - rc.left, rc.bottom - rc.top);
                    ReleaseDC(hwnd, hdc);
                }
            }
        }
        return 0;

    case WM_PAINT: {
        // No BeginPaint: in JG OS it clears the window first, which shows as a dark flash over the
        // video, and the window already counts as painted when this message arrives.
        HDC hdc = GetDC(hwnd);
        if (hdc) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            PaintPlayer(g_app, hdc, rc.right - rc.left, rc.bottom - rc.top);
            ReleaseDC(hwnd, hdc);
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK:
        if (!g_app.browserMode) {
            ToggleFullscreen(g_app);
        } else {
            ActivateSelectedBrowserItem(g_app);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        int mx = (int)(short)LOWORD(lp);
        int my = (int)(short)HIWORD(lp);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left, ch = rc.bottom - rc.top;

        if (g_app.browserMode) {
            if (my >= 8 && my <= 36 && mx >= cw - 112 && g_app.engine.IsPlaying()) {
                g_app.browserMode = false;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (my >= 52 && my < ch - 28) {
                int idx = g_app.scrollIdx + (my - 52) / 30;
                if (idx >= 0 && idx < (int)g_app.items.size()) {
                    if (idx == g_app.selectedIdx) ActivateSelectedBrowserItem(g_app);
                    else { g_app.selectedIdx = idx; InvalidateRect(hwnd, nullptr, FALSE); }
                }
            }
            return 0;
        }

        if (g_app.isFullscreen) {
            bool wasVisible = g_app.barPainted;
            ShowControlBar(g_app);
            if (!wasVisible) return 0;
        }
        if (my >= ch - kCtrlBarH) {
            int by = ch - kCtrlBarH;
            if (my >= by + 2 && my <= by + 16 && mx >= 12 && mx <= cw - 12) {
                double frac = (double)(mx - 12) / (double)std::max(1, cw - 24);
                g_app.engine.SeekToFraction(frac);
                return 0;
            }
            int btnY = by + 18;
            if (my >= btnY && my <= btnY + 28) {
                if (mx >= 12 && mx <= 76) g_app.engine.TogglePause();
                else if (mx >= 82 && mx <= 136) g_app.engine.SeekRelativeSeconds(-10);
                else if (mx >= 142 && mx <= 196) g_app.engine.SeekRelativeSeconds(10);
                else if (mx >= 202 && mx <= 260) {
                    if (g_app.items.empty()) PopulateBrowser(g_app, L"");
                    g_app.browserMode = true;
                }
                else if (mx >= 266 && mx <= 342) g_app.engine.CycleAudioTrack();
                else if (mx >= 348 && mx <= 406) StepWindowSize(g_app, false);
                else if (mx >= 412 && mx <= 470) StepWindowSize(g_app, true);
                else if (mx >= 476 && mx <= 540) ToggleFullscreen(g_app);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }

    case WM_KEYDOWN:
        if (g_app.browserMode) {
            if (wp == VK_UP && g_app.selectedIdx > 0) g_app.selectedIdx--;
            else if (wp == VK_DOWN && g_app.selectedIdx + 1 < (int)g_app.items.size()) g_app.selectedIdx++;
            else if (wp == VK_RETURN) ActivateSelectedBrowserItem(g_app);
            else if (wp == VK_BACK && !g_app.curDir.empty()) {
                g_app.selectedIdx = 0;
                ActivateSelectedBrowserItem(g_app);
            } else if (wp == VK_ESCAPE && g_app.engine.IsPlaying()) {
                g_app.browserMode = false;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        switch (wp) {
        case VK_SPACE: g_app.engine.TogglePause(); break;
        case VK_LEFT:  g_app.engine.SeekRelativeSeconds(-10); break;
        case VK_RIGHT: g_app.engine.SeekRelativeSeconds(10); break;
        case VK_UP:    g_app.engine.AdjustVolume(10); break;
        case VK_DOWN:  g_app.engine.AdjustVolume(-10); break;
        case 'A':      g_app.engine.CycleAudioTrack(); break;
        case 'O':
            if (g_app.items.empty()) PopulateBrowser(g_app, L"");
            g_app.browserMode = true;
            break;
        case 'F':
        case VK_F11:
            ToggleFullscreen(g_app);
            break;
        case VK_ESCAPE:
            if (g_app.isFullscreen) ToggleFullscreen(g_app);
            else PostQuitMessage(0);
            break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_CHAR:
        if (!g_app.browserMode) {
            if (wp == L'+' || wp == L'=') StepWindowSize(g_app, true);
            else if (wp == L'-') StepWindowSize(g_app, false);
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, kUiTimerId);
        g_app.engine.Stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void SilentAvLog(void*, int, const char*, va_list) {}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nShow)
{
    av_log_set_level(AV_LOG_QUIET);
    av_log_set_callback(SilentAvLog);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hbrBackground = CreateSolidBrush(RGB(14, 18, 26));
    wc.lpszClassName = kWndClass;
    RegisterClassExW(&wc);

    g_app.uiFont = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
    g_app.subFont = CreateFontW(22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");

    int winW = 1120, winH = 700;
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    if (sw > 0 && winW > sw - 40) winW = sw - 40;
    if (sh > 0 && winH > sh - 60) winH = sh - 60;
    int wx = std::max(10, (sw - winW) / 2);
    int wy = std::max(10, (sh - winH) / 2);

    std::wstring argPath = ParseFirstFileArg();
    if (!argPath.empty()) {
        g_app.browserMode = false;
        size_t sl = argPath.find_last_of(L"\\/");
        if (sl != std::wstring::npos) PopulateBrowser(g_app, argPath.substr(0, sl + 1));
    } else {
        g_app.browserMode = true;
        PopulateBrowser(g_app, L"");
    }

    g_app.hwnd = CreateWindowExW(
        0, kWndClass, L"JG Video Player Pro (FFmpeg)",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        wx, wy, winW, winH, nullptr, nullptr, hInst, nullptr);

    if (!g_app.hwnd) return 1;
    ShowWindow(g_app.hwnd, nShow ? nShow : SW_SHOW);
    UpdateWindow(g_app.hwnd);

    if (!argPath.empty()) {
        RECT rc{};
        GetClientRect(g_app.hwnd, &rc);
        g_app.engine.SetTargetRenderSize(rc.right - rc.left, std::max(100, (int)(rc.bottom - rc.top - kCtrlBarH - kTopBarH)));
        g_app.engine.OpenAndPlay(argPath);
        SetWindowTextW(g_app.hwnd, (L"JG Video Player - " + argPath).c_str());
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_app.backBmp) DeleteObject(g_app.backBmp);
    if (g_app.backDC) DeleteDC(g_app.backDC);
    if (g_app.uiFont) DeleteObject(g_app.uiFont);
    if (g_app.subFont) DeleteObject(g_app.subFont);
    return (int)msg.wParam;
}
