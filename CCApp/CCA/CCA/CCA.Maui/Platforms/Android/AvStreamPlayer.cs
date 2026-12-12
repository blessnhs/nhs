using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Threading;
using Android.Media;
using Android.OS;
using Android.Views;
using DependencyHelper.Droid;

namespace CCA.Droid
{
    /// <summary>
    /// 시청자 쪽 재생기. NetProcess.AvQueue 의 AV_FRAME_RES 를 꺼내
    /// H.264 → Surface(TextureView), AAC → AudioTrack 으로 하드웨어 디코딩한다.
    ///
    /// 영상/음성은 같은 pts 를 쓰므로 하나의 시계(pts → System.nanoTime)에 맞춰 재생한다.
    /// 네트워크 흔들림은 LatencyUs 만큼 버퍼링해서 흡수하고, 크게 밀리면 다음 키프레임부터 다시 맞춘다.
    /// </summary>
    public class AvStreamPlayer
    {
        public const long LatencyUs = 150000;          // 지터 버퍼 (0.15초, 예전 0.3초)
        const long CatchUpThresholdNs = 150L * 1000000;   // 버퍼가 목표보다 이만큼 넘게 쌓이면 따라잡는다
        const long VideoDecodeAheadNs = 100L * 1000000;
        const long VideoLateDropNs = 120L * 1000000;
        const long AudioFeedAheadNs = 80L * 1000000;
        const long DiscontinuityUs = 1000000;          // pts 가 1초 넘게 튀면 (카메라 재시작 등) 새로 맞춘다
        const long AudioLateDropNs = 250L * 1000000;
        const int MaxVideoPending = 72;                // 약 3초(24fps) 넘게 밀리면 리셋

        const int TRY_AGAIN_LATER = -1;
        const int OUTPUT_FORMAT_CHANGED = -2;
        const int FLAG_KEY = 1;
        const int FLAG_CONFIG = 2;

        /// (width, height, rotation) 이 바뀌면 호출 (영상 스레드에서 호출됨)
        public event Action<int, int, int> FormatChanged;

        /// 녹화 중 해상도/설정 변경 또는 오류로 자동 종료될 때 호출
        public event Action<RecordingResult> RecordingStoppedUnexpectedly;

        public int VideoWidth { get; private set; }
        public int VideoHeight { get; private set; }
        public int VideoRotation { get; private set; }
        public long FramesRendered;
        public long FramesDropped;

        readonly object recordLock = new object();
        AvStreamRecorder activeRecorder;
        byte[] latestVideoCsd;
        byte[] latestAudioCsd;
        int latestSampleRate = 44100;
        int latestChannels = 1;

        public bool IsRecording
        {
            get
            {
                lock (recordLock)
                    return activeRecorder != null && activeRecorder.IsActive;
            }
        }

        public DateTime? RecordingStartedAtUtc
        {
            get
            {
                lock (recordLock)
                    return activeRecorder != null && activeRecorder.IsActive ? activeRecorder.StartedAtUtc : null;
            }
        }

        public bool StartRecording(Android.Content.Context context, int userRotation, out string error)
        {
            error = null;
            lock (recordLock)
            {
                if (activeRecorder != null && activeRecorder.IsActive)
                    return true;

                if (VideoWidth <= 0 || VideoHeight <= 0 || latestVideoCsd == null)
                {
                    error = "영상 수신 후 저장할 수 있습니다.";
                    return false;
                }

                try
                {
                    int totalRotation = ((VideoRotation + userRotation) % 360 + 360) % 360;
                    var rec = new AvStreamRecorder(
                        context,
                        VideoWidth,
                        VideoHeight,
                        totalRotation,
                        latestVideoCsd,
                        latestAudioCsd,
                        latestSampleRate,
                        latestChannels);
                    rec.StoppedUnexpectedly += result =>
                    {
                        lock (recordLock)
                        {
                            if (ReferenceEquals(activeRecorder, rec))
                                activeRecorder = null;
                        }
                        RecordingStoppedUnexpectedly?.Invoke(result);
                    };
                    activeRecorder = rec;
                    return true;
                }
                catch (Exception ex)
                {
                    ErrorReporter.Report("Record", ex);
                    error = $"저장 시작 실패: {ex.Message}";
                    return false;
                }
            }
        }

        public RecordingResult StopRecording()
        {
            AvStreamRecorder rec;
            lock (recordLock)
            {
                rec = activeRecorder;
                activeRecorder = null;
            }
            return rec?.Stop();
        }

        Surface surface;
        volatile bool running;
        volatile int generation;
        Thread videoThread, audioThread;

        readonly object clockLock = new object();
        long baseWallNs = -1;
        long basePtsUs;

        readonly ConcurrentQueue<AV_SAMPLE> audioIn = new ConcurrentQueue<AV_SAMPLE>();

        static long NowNs() { return Java.Lang.JavaSystem.NanoTime(); }

        public void Start(Surface outputSurface)
        {
            Stop();
            surface = outputSurface;

            AV_FRAME_RES old;
            while (NetProcess.AvQueue.TryDequeue(out old)) ;
            AV_SAMPLE olds;
            while (audioIn.TryDequeue(out olds)) ;
            ResetClock();

            int gen = ++generation;
            running = true;
            videoThread = new Thread(() => VideoLoop(gen)) { IsBackground = true, Name = "av-play-video" };
            audioThread = new Thread(() => AudioLoop(gen)) { IsBackground = true, Name = "av-play-audio" };
            videoThread.Start();
            audioThread.Start();
        }

        public void Stop()
        {
            StopRecording();
            if (!running)
                return;
            running = false;
            generation++;
            videoThread?.Join(700);
            audioThread?.Join(700);
            videoThread = audioThread = null;
        }

        // ---------------- clock ----------------
        void ResetClock()
        {
            lock (clockLock) { baseWallNs = -1; }
        }

        long PtsToWallNs(long ptsUs)
        {
            lock (clockLock)
            {
                if (baseWallNs < 0)
                {
                    baseWallNs = NowNs() + LatencyUs * 1000;
                    basePtsUs = ptsUs;
                }
                return baseWallNs + (ptsUs - basePtsUs) * 1000;
            }
        }

        // 네트워크가 느려져 도착 자체가 늦으면 재생 시점을 뒤로 미뤄(재버퍼링) 끊김 대신 잠깐 멈춤.
        // 반대로 네트워크가 회복돼 버퍼가 목표(LatencyUs)보다 많이 쌓이면 재생 시점을 앞당겨 따라잡는다.
        // (예전엔 뒤로 미루기만 해서 한 번 밀린 지연이 영원히 남았다 → "점점 느려짐")
        void AdjustForLateArrival(long ptsUs)
        {
            long ahead = PtsToWallNs(ptsUs) - NowNs();     // 방금 도착한 프레임이 화면에 나오기까지 남은 시간
            if (-ahead > 150L * 1000000)
            {
                lock (clockLock) { baseWallNs += -ahead + 50L * 1000000; }
            }
            else if (ahead > LatencyUs * 1000 + CatchUpThresholdNs)
            {
                // 초과분의 절반씩 당긴다 (몇 프레임에 걸쳐 부드럽게). 늦어진 프레임은 디코딩 후 건너뜀
                long excess = ahead - LatencyUs * 1000;
                lock (clockLock) { baseWallNs -= excess / 2; }
            }
        }

        // =================================================================
        // Video
        // =================================================================
        bool Alive(int gen) { return running && gen == generation; }

        void VideoLoop(int gen)
        {
            MediaCodec decoder = null;
            var pending = new Queue<AV_SAMPLE>();
            var info = new MediaCodec.BufferInfo();
            byte[] videoCsd = null;
            bool waitingKey = true;
            bool csdQueued = false;
            long lastVideoPts = long.MinValue;

            try
            {
                while (Alive(gen))
                {
                    bool busy = false;
                  try
                  {

                    // 1) 수신 큐 → 영상/음성 분리
                    AV_FRAME_RES frame;
                    while (NetProcess.AvQueue.TryDequeue(out frame))
                    {
                        busy = true;
                        if (frame.VarWidth != VideoWidth || frame.VarHeight != VideoHeight || frame.VarRotation != VideoRotation)
                        {
                            VideoWidth = frame.VarWidth;
                            VideoHeight = frame.VarHeight;
                            VideoRotation = frame.VarRotation;
                            AvStreamRecorder fmtRec;
                            lock (recordLock) fmtRec = activeRecorder;
                            fmtRec?.OnVideoFormat(VideoWidth, VideoHeight);
                            try { FormatChanged?.Invoke(VideoWidth, VideoHeight, VideoRotation); } catch { }
                        }

                        AvStreamRecorder rec;
                        lock (recordLock) rec = activeRecorder;

                        foreach (var s in frame.VarSamples)
                        {
                            if (s.VarKind == 1)
                            {
                                if ((s.VarFlags & FLAG_CONFIG) != 0)
                                {
                                    byte[] acsd = s.VarData.ToByteArray();
                                    int sr = 44100, ch = 1;
                                    ParseAudioSpecificConfig(acsd, ref sr, ref ch);
                                    lock (recordLock)
                                    {
                                        latestAudioCsd = acsd;
                                        latestSampleRate = sr;
                                        latestChannels = ch;
                                    }
                                    rec?.OnAudioConfig(acsd, sr, ch);
                                }
                                else
                                {
                                    rec?.OnSample(s);
                                }
                                audioIn.Enqueue(s);
                                continue;
                            }

                            if ((s.VarFlags & FLAG_CONFIG) != 0)
                            {
                                byte[] csd = s.VarData.ToByteArray();
                                lock (recordLock) latestVideoCsd = csd;
                                rec?.OnVideoConfig(csd);
                                if (videoCsd == null || !SameBytes(videoCsd, csd))
                                {
                                    // 카메라 전환/재시작 → 디코더 새로
                                    videoCsd = csd;
                                    ReleaseCodec(ref decoder);
                                    csdQueued = false;
                                    waitingKey = true;
                                    pending.Clear();
                                    ResetClock();
                                }
                                continue;
                            }

                            rec?.OnSample(s);

                            // 카메라 재시작/전환 등으로 pts 가 크게 튀면 버퍼를 비우고 다음 키프레임부터
                            if (lastVideoPts != long.MinValue && Math.Abs(s.VarPts - lastVideoPts) > DiscontinuityUs)
                            {
                                pending.Clear();
                                waitingKey = true;
                                ResetClock();
                                if (decoder != null)
                                {
                                    try { decoder.Flush(); } catch { ReleaseCodec(ref decoder); }
                                    csdQueued = false;
                                }
                            }
                            lastVideoPts = s.VarPts;

                            if (waitingKey)
                            {
                                if ((s.VarFlags & FLAG_KEY) == 0)
                                    continue;
                                waitingKey = false;
                            }

                            AdjustForLateArrival(s.VarPts);
                            pending.Enqueue(s);
                        }
                    }

                    // 2) 너무 밀렸으면 버리고 다음 키프레임부터 (지연이 계속 쌓이지 않게)
                    if (pending.Count > MaxVideoPending)
                    {
                        FramesDropped += pending.Count;
                        pending.Clear();
                        waitingKey = true;
                        ResetClock();
                        if (decoder != null)
                        {
                            try { decoder.Flush(); } catch { ReleaseCodec(ref decoder); }
                            csdQueued = false;
                        }
                    }

                    // 3) 디코더 준비
                    if (decoder == null && videoCsd != null && pending.Count > 0 && surface != null && surface.IsValid)
                    {
                        decoder = CreateVideoDecoder(videoCsd);
                        csdQueued = false;
                    }

                    if (decoder != null)
                    {
                        // flush 뒤에는 SPS/PPS 를 다시 넣는다
                        if (!csdQueued)
                            csdQueued = QueueInput(decoder, videoCsd, 0, (MediaCodecBufferFlags)2 /*CODEC_CONFIG*/);

                        // 4) 입력: 재생 시점 150ms 전까지만 미리 디코딩
                        while (csdQueued && pending.Count > 0)
                        {
                            var s = pending.Peek();
                            if (PtsToWallNs(s.VarPts) - NowNs() > VideoDecodeAheadNs)
                                break;
                            if (!QueueInput(decoder, s.VarData.ToByteArray(), s.VarPts, 0))
                                break;
                            pending.Dequeue();
                            busy = true;
                        }

                        // 5) 출력: pts 시각에 맞춰 화면에 표시
                        while (true)
                        {
                            int index = decoder.DequeueOutputBuffer(info, 0);
                            if (index == TRY_AGAIN_LATER)
                                break;
                            if (index < 0)
                                continue;
                            busy = true;

                            long due = PtsToWallNs(info.PresentationTimeUs);
                            long now = NowNs();
                            if (now - due > VideoLateDropNs)
                            {
                                decoder.ReleaseOutputBuffer(index, false);
                                FramesDropped++;
                            }
                            else if (Build.VERSION.SdkInt >= BuildVersionCodes.Lollipop)
                            {
                                decoder.ReleaseOutputBuffer(index, Math.Max(due, now));
                                FramesRendered++;
                            }
                            else
                            {
                                long waitMs = (due - now) / 1000000;
                                if (waitMs > 0)
                                    Thread.Sleep((int)Math.Min(waitMs, 100));
                                decoder.ReleaseOutputBuffer(index, true);
                                FramesRendered++;
                            }
                        }
                    }

                  }
                  catch (Exception ex)
                  {
                    // 디코더 오류(서피스 무효 등)로 스레드가 죽으면 음성 분배도 멈추므로, 디코더만 정리하고 계속
                    Method_Android.NotificationException(ex);
                    ReleaseCodec(ref decoder);
                    csdQueued = false;
                    waitingKey = true;
                    pending.Clear();
                    Thread.Sleep(200);
                  }

                    if (!busy)
                        Thread.Sleep(5);
                }
            }
            finally
            {
                ReleaseCodec(ref decoder);
            }
        }

        MediaCodec CreateVideoDecoder(byte[] csd)
        {
            int w = VideoWidth > 0 ? VideoWidth : 1280;
            int h = VideoHeight > 0 ? VideoHeight : 720;

            var format = MediaFormat.CreateVideoFormat("video/avc", w, h);
            format.SetInteger(MediaFormat.KeyMaxInputSize, Math.Max(w * h, 256 * 1024));

            // SPS → csd-0, PPS → csd-1 (일부 기기는 configure 때 있어야 함)
            var nals = SplitAnnexB(csd);
            if (nals.Count >= 2)
            {
                format.SetByteBuffer("csd-0", Java.Nio.ByteBuffer.Wrap(nals[0]));
                format.SetByteBuffer("csd-1", Java.Nio.ByteBuffer.Wrap(nals[1]));
            }

            var codec = MediaCodec.CreateDecoderByType("video/avc");
            codec.Configure(format, surface, null, MediaCodecConfigFlags.None);
            codec.Start();
            return codec;
        }

        // =================================================================
        // Audio
        // =================================================================
        void AudioLoop(int gen)
        {
            MediaCodec decoder = null;
            AudioTrack track = null;
            var pending = new Queue<AV_SAMPLE>();
            var info = new MediaCodec.BufferInfo();
            byte[] audioCsd = null;
            int sampleRate = 44100, channels = 1;
            byte[] pcm = null;
            long lastAudioPts = long.MinValue;

            try
            {
                while (Alive(gen))
                {
                    bool busy = false;

                    AV_SAMPLE s;
                    while (audioIn.TryDequeue(out s))
                    {
                        busy = true;
                        if ((s.VarFlags & FLAG_CONFIG) != 0)
                        {
                            byte[] csd = s.VarData.ToByteArray();
                            if (audioCsd == null || !SameBytes(audioCsd, csd))
                            {
                                audioCsd = csd;
                                ParseAudioSpecificConfig(csd, ref sampleRate, ref channels);
                                ReleaseCodec(ref decoder);
                                ReleaseTrack(ref track);
                                pending.Clear();
                            }
                            continue;
                        }
                        if (lastAudioPts != long.MinValue && Math.Abs(s.VarPts - lastAudioPts) > DiscontinuityUs)
                            pending.Clear();
                        lastAudioPts = s.VarPts;
                        pending.Enqueue(s);
                    }

                    if (pending.Count > 200)
                        pending.Clear();

                    if (decoder == null && audioCsd != null)
                    {
                        var format = MediaFormat.CreateAudioFormat("audio/mp4a-latm", sampleRate, channels);
                        format.SetByteBuffer("csd-0", Java.Nio.ByteBuffer.Wrap(audioCsd));
                        format.SetInteger(MediaFormat.KeyIsAdts, 0);
                        decoder = MediaCodec.CreateDecoderByType("audio/mp4a-latm");
                        decoder.Configure(format, null, null, MediaCodecConfigFlags.None);
                        decoder.Start();
                    }

                    if (decoder != null)
                    {
                        // 입력: 재생 시점 직전에 넣는다 (AudioTrack 버퍼 지연만큼 살짝 일찍)
                        while (pending.Count > 0)
                        {
                            var a = pending.Peek();
                            long due = PtsToWallNs(a.VarPts);
                            long now = NowNs();
                            if (now - due > AudioLateDropNs)
                            {
                                pending.Dequeue();
                                continue;
                            }
                            if (due - now > AudioFeedAheadNs)
                                break;
                            if (!QueueInput(decoder, a.VarData.ToByteArray(), a.VarPts, 0))
                                break;
                            pending.Dequeue();
                            busy = true;
                        }

                        // 출력: PCM → AudioTrack
                        while (true)
                        {
                            int index = decoder.DequeueOutputBuffer(info, 0);
                            if (index == TRY_AGAIN_LATER)
                                break;
                            if (index == OUTPUT_FORMAT_CHANGED)
                            {
                                var of = decoder.OutputFormat;
                                sampleRate = of.GetInteger(MediaFormat.KeySampleRate);
                                channels = of.GetInteger(MediaFormat.KeyChannelCount);
                                ReleaseTrack(ref track);
                                continue;
                            }
                            if (index < 0)
                                continue;
                            busy = true;

                            try
                            {
                                if (info.Size > 0)
                                {
                                    if (track == null)
                                        track = CreateTrack(sampleRate, channels);

                                    var buf = GetOutputBuffer(decoder, index);
                                    if (pcm == null || pcm.Length < info.Size)
                                        pcm = new byte[info.Size];
                                    buf.Position(info.Offset);
                                    buf.Limit(info.Offset + info.Size);
                                    buf.Get(pcm, 0, info.Size);
                                    track?.Write(pcm, 0, info.Size);
                                }
                            }
                            finally
                            {
                                decoder.ReleaseOutputBuffer(index, false);
                            }
                        }
                    }

                    if (!busy)
                        Thread.Sleep(5);
                }
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
            finally
            {
                ReleaseCodec(ref decoder);
                ReleaseTrack(ref track);
            }
        }

        static AudioTrack CreateTrack(int sampleRate, int channels)
        {
            var chOut = channels >= 2 ? ChannelOut.Stereo : ChannelOut.Mono;
            int minBuf = AudioTrack.GetMinBufferSize(sampleRate, chOut, Android.Media.Encoding.Pcm16bit);
            int bufferSize = Math.Max(minBuf * 2, 8192);
            AudioTrack track;
            if (OperatingSystem.IsAndroidVersionAtLeast(29))
            {
                // Prevent Android Live Caption from capturing live camera audio.
                using var attributesBuilder = new AudioAttributes.Builder();
                using var attributes = attributesBuilder
                    .SetUsage(AudioUsageKind.Media)
                    .SetAllowedCapturePolicy(CapturePolicies.ByNone)
                    .Build();
                using var formatBuilder = new AudioFormat.Builder();
                using var format = formatBuilder
                    .SetSampleRate(sampleRate)
                    .SetChannelMask(chOut)
                    .SetEncoding(Android.Media.Encoding.Pcm16bit)
                    .Build();
                using var trackBuilder = new AudioTrack.Builder();
                track = trackBuilder
                    .SetAudioAttributes(attributes)
                    .SetAudioFormat(format)
                    .SetBufferSizeInBytes(bufferSize)
                    .SetTransferMode(AudioTrackMode.Stream)
                    .Build();
            }
            else
            {
                track = new AudioTrack(Android.Media.Stream.Music, sampleRate, chOut, Android.Media.Encoding.Pcm16bit,
                    bufferSize, AudioTrackMode.Stream);
            }
            if (track.State != AudioTrackState.Initialized)
            {
                track.Release();
                return null;
            }
            track.Play();
            return track;
        }

        // AudioSpecificConfig: objectType(5) freqIndex(4) channelConfig(4)
        static void ParseAudioSpecificConfig(byte[] asc, ref int sampleRate, ref int channels)
        {
            int[] rates = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
            if (asc == null || asc.Length < 2)
                return;
            int freqIndex = ((asc[0] & 0x07) << 1) | ((asc[1] >> 7) & 0x01);
            int ch = (asc[1] >> 3) & 0x0F;
            if (freqIndex < rates.Length)
                sampleRate = rates[freqIndex];
            if (ch > 0)
                channels = ch;
        }

        // =================================================================
        // helpers
        // =================================================================
        static bool QueueInput(MediaCodec codec, byte[] data, long pts, MediaCodecBufferFlags flags)
        {
            int index = codec.DequeueInputBuffer(0);
            if (index < 0)
                return false;

            Java.Nio.ByteBuffer buf;
            if (Build.VERSION.SdkInt >= BuildVersionCodes.Lollipop)
                buf = codec.GetInputBuffer(index);
            else
#pragma warning disable CS0618
                buf = codec.GetInputBuffers()[index];
#pragma warning restore CS0618

            buf.Clear();
            if (data.Length > buf.Capacity())
            {
                // 버퍼보다 큰 프레임: 빈 입력으로 반납하고 건너뜀
                codec.QueueInputBuffer(index, 0, 0, pts, 0);
                return true;
            }
            buf.Put(data);
            codec.QueueInputBuffer(index, 0, data.Length, pts, flags);
            return true;
        }

        static Java.Nio.ByteBuffer GetOutputBuffer(MediaCodec codec, int index)
        {
            if (Build.VERSION.SdkInt >= BuildVersionCodes.Lollipop)
                return codec.GetOutputBuffer(index);
#pragma warning disable CS0618
            return codec.GetOutputBuffers()[index];
#pragma warning restore CS0618
        }

        static void ReleaseCodec(ref MediaCodec codec)
        {
            if (codec == null)
                return;
            try { codec.Stop(); } catch { }
            try { codec.Release(); } catch { }
            codec = null;
        }

        static void ReleaseTrack(ref AudioTrack track)
        {
            if (track == null)
                return;
            try { track.Stop(); } catch { }
            try { track.Release(); } catch { }
            track = null;
        }

        static bool SameBytes(byte[] a, byte[] b)
        {
            if (a.Length != b.Length)
                return false;
            for (int i = 0; i < a.Length; i++)
                if (a[i] != b[i])
                    return false;
            return true;
        }

        // Annex-B (00 00 01 / 00 00 00 01) 을 NAL 단위로 자른다. 시작코드 포함
        internal static List<byte[]> SplitAnnexB(byte[] data)
        {
            var starts = new List<int>();
            for (int i = 0; i + 3 <= data.Length; i++)
            {
                if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
                {
                    int st = (i > 0 && data[i - 1] == 0) ? i - 1 : i;
                    starts.Add(st);
                    i += 2;
                }
            }
            var list = new List<byte[]>();
            for (int k = 0; k < starts.Count; k++)
            {
                int st = starts[k];
                int en = k + 1 < starts.Count ? starts[k + 1] : data.Length;
                var nal = new byte[en - st];
                Buffer.BlockCopy(data, st, nal, 0, nal.Length);
                list.Add(nal);
            }
            return list;
        }
    }
}
