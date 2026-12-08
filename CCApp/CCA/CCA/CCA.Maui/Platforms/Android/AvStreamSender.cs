using Image = Android.Media.Image;
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Threading;
using Android.Media;
using Android.OS;
using Google.Protobuf;
using DependencyHelper.Droid;

namespace CCA.Droid
{
    /// <summary>
    /// 카메라 쪽 송신기. 카메라 프리뷰(NV21)를 H.264 로, 마이크를 AAC 로 하드웨어 인코딩해서
    /// 같은 시계(pts)로 묶어 AV_FRAME_REQ 하나로 보낸다.
    ///
    ///   Start(w, h, rotation)  → 카메라 프리뷰 시작 후
    ///   PushNv21(data)         → OnPreviewFrame 에서 매 프레임 (fps 는 내부에서 제한)
    ///   SetAudioEnabled(bool)  → MIC 버튼
    ///   SetBitrate(bps)        → 화질 Up/Down
    ///   Stop()                 → 카메라 정지/전환 전
    ///
    /// 스레드: video(인코딩) / audio(녹음+인코딩) / send(묶어서 전송). UI 스레드는 프레임 복사만 한다.
    /// </summary>
    public class AvStreamSender
    {
        // 무료: SD 640x480 이하 / 프리미엄: HD 1280x720 이하 (24fps)
        public const int Fps = 24;
        public const int MaxWidth = SubscriptionPlan.FreeMaxWidth, MaxHeight = SubscriptionPlan.FreeMaxHeight;
        public static int CurrentMaxWidth => User.IsPremium ? SubscriptionPlan.PremiumMaxWidth : SubscriptionPlan.FreeMaxWidth;
        public static int CurrentMaxHeight => User.IsPremium ? SubscriptionPlan.PremiumMaxHeight : SubscriptionPlan.FreeMaxHeight;
        // 3초 (예전 1초). 화면이 깨지거나 새 시청자가 붙거나 경로가 바뀌면 그때그때 키프레임을 요청하므로
        // 주기 키프레임은 안전망. 키프레임이 줄어든 만큼 같은 비트레이트에서 화질이 좋아진다
        public const int KeyFrameIntervalSec = 3;
        public const int AudioSampleRate = 44100;
        public const int AudioBitrate = 32000;         // 음성 통화 수준 (예전 64k)

        const int TRY_AGAIN_LATER = -1;                // MediaCodec.INFO_TRY_AGAIN_LATER
        const int FLAG_KEY = 1;                        // AV_SAMPLE.var_flags
        const int FLAG_CONFIG = 2;
        const int CODEC_FLAG_KEY = 1;                  // MediaCodec.BUFFER_FLAG_KEY_FRAME
        const int CODEC_FLAG_CONFIG = 2;               // MediaCodec.BUFFER_FLAG_CODEC_CONFIG
        const int COLOR_YUV420_PLANAR = 19;
        const int COLOR_YUV420_SEMIPLANAR = 21;
        const int COLOR_YUV420_FLEXIBLE = 0x7F420888;

        const int MAX_SEND_BACKLOG = 45;               // 이만큼 밀리면 (약 1~2초) 다음 키프레임까지 영상 버림
        const int MAX_BATCH_BYTES = 180 * 1024;

        // ---- 상태 ----
        volatile bool running;
        volatile int generation;                       // Stop 뒤 늦게 끝나는 이전 스레드가 새 세션에서 계속 돌지 않도록
        volatile bool audioEnabled = true;
        volatile bool talkbackMuted;
        volatile bool hasViewers = true;

        /// <summary>시청자 말하기 재생 중 하울링 방지를 위해 카메라 마이크 송신을 일시 음소거한다.</summary>
        public void SetTalkbackMuted(bool muted) => talkbackMuted = muted;

        /// <summary>녹음된 PCM 청크 콜백 (소리 감지 엔진 공유용 — 중복 AudioRecord 방지).</summary>
        public Action<byte[], int> OnAudioPcm;
        volatile bool needKeyFrame;
        volatile int pendingBitrate;
        bool dropUntilKey;

        public int Width { get; private set; }
        public int Height { get; private set; }
        public int Rotation { get; private set; }
        public int Bitrate { get; private set; }
        public bool AudioEnabled => audioEnabled;
        public bool IsRunning => running;
        public bool IsRecordingEventClip => eventRecorder.IsRecording;

        readonly EventClipRecorder eventRecorder = new EventClipRecorder();

        public void TriggerEventClip(AlertEventType type, int level, string camName)
        {
            if (!running)
                return;
            eventRecorder.Trigger(type, level, camName, Width, Height, Rotation, videoConfig, audioConfig);
            RequestKeyFrame();
        }

        // 전체 공용 시계: 카메라 전환으로 Start 를 다시 해도 pts 가 계속 증가해야 시청자 쪽 재생이 안 멈춘다
        static readonly Stopwatch clock = Stopwatch.StartNew();
        long lastFrameUs = -1000000000L;

        // UI 스레드 → video 스레드 (가장 최신 프레임 1장만 유지)
        readonly object frameLock = new object();
        byte[] pendingFrame, workFrame;
        long pendingPts;
        bool hasFrame;
        readonly AutoResetEvent frameEvent = new AutoResetEvent(false);

        Thread videoThread, audioThread, sendThread;
        BlockingCollection<AV_SAMPLE> outQueue;

        byte[] videoConfig;     // SPS/PPS
        byte[] audioConfig;     // AudioSpecificConfig

        long NowUs() { return clock.Elapsed.Ticks / 10; }

        public static int DefaultBitrate(int w, int h)
        {
            int maxBps = User.IsPremium ? 2500000 : 1500000;
            int bps = (int)(w * (long)h * Fps / 10);          // 640x480@24 ≈ 0.74 Mbps, 1280x720@24 ≈ 2.2 Mbps
            return Math.Max(300000, Math.Min(maxBps, bps));
        }

        public void Start(int width, int height, int rotation)
        {
            Stop();

            Width = width;
            Height = height;
            Rotation = rotation;
            if (Bitrate <= 0)
                Bitrate = DefaultBitrate(width, height);

            videoConfig = null;
            audioConfig = null;
            dropUntilKey = false;
            needKeyFrame = false;
            lastFrameUs = -1000000000L;
            pendingFrame = null;
            workFrame = null;
            hasFrame = false;
            chromaLayout = 0;

            outQueue = new BlockingCollection<AV_SAMPLE>(new ConcurrentQueue<AV_SAMPLE>());
            int gen = ++generation;
            running = true;

            videoThread = new Thread(() => VideoLoop(gen)) { IsBackground = true, Name = "av-video" };
            sendThread = new Thread(() => SendLoop(gen)) { IsBackground = true, Name = "av-send" };
            videoThread.Start();
            sendThread.Start();
            if (hasViewers && audioEnabled)
                StartAudioThread();
        }

        public void Stop()
        {
            eventRecorder.Stop();
            if (!running)
                return;
            running = false;
            generation++;
            frameEvent.Set();
            try { outQueue?.CompleteAdding(); } catch { }

            videoThread?.Join(700);
            audioThread?.Join(700);
            sendThread?.Join(300);
            videoThread = audioThread = sendThread = null;
        }

        /// OnPreviewFrame 에서 호출. Fps 를 넘는 프레임은 버린다.
        public void PushNv21(byte[] nv21)
        {
            if (!running || nv21 == null)
                return;

            int need = Width * Height * 3 / 2;
            if (nv21.Length < need)
                return;

            long now = NowUs();
            if (now - lastFrameUs < 1000000L / Fps - 5000)
                return;
            lastFrameUs = now;

            lock (frameLock)
            {
                if (pendingFrame == null || pendingFrame.Length != need)
                    pendingFrame = new byte[need];
                Buffer.BlockCopy(nv21, 0, pendingFrame, 0, need);
                pendingPts = now;
                hasFrame = true;
            }
            frameEvent.Set();
        }

        public void SetAudioEnabled(bool on)
        {
            if (audioEnabled == on)
                return;
            audioEnabled = on;
            if (on && running && hasViewers)
                StartAudioThread();
            // off: audio 스레드가 플래그를 보고 스스로 종료
        }

        /// 시청자 유무. 없으면 마이크 녹음을 멈추고(오디오 스레드 종료), 다시 생기면 키프레임부터 재개
        public void SetHasViewers(bool on)
        {
            if (hasViewers == on)
                return;
            hasViewers = on;
            if (on && running)
            {
                RequestKeyFrame();
                if (audioEnabled)
                    StartAudioThread();
            }
        }

        public void SetBitrate(int bps)
        {
            Bitrate = Math.Max(200000, Math.Min(4000000, bps));
            pendingBitrate = Bitrate;
        }

        public void RequestKeyFrame()
        {
            needKeyFrame = true;
        }

        // =================================================================
        // Video
        // =================================================================
        bool Alive(int gen) { return running && gen == generation; }

        void VideoLoop(int gen)
        {
            MediaCodec codec = null;
            try
            {
                bool useImageInput;
                int colorFormat;
                codec = CreateVideoEncoder(out useImageInput, out colorFormat);
                if (codec == null)
                    return;

                var info = new MediaCodec.BufferInfo();
                byte[] convert = null;

                while (Alive(gen))
                {
                    frameEvent.WaitOne(30);

                    byte[] frame = null;
                    long pts = 0;
                    lock (frameLock)
                    {
                        if (hasFrame)
                        {
                            var t = workFrame; workFrame = pendingFrame; pendingFrame = t;
                            frame = workFrame;
                            pts = pendingPts;
                            hasFrame = false;
                        }
                    }

                    if (pendingBitrate > 0)
                    {
                        var b = new Bundle();
                        b.PutInt("video-bitrate", pendingBitrate);      // MediaCodec.PARAMETER_KEY_VIDEO_BITRATE
                        codec.SetParameters(b);
                        pendingBitrate = 0;
                    }
                    if (needKeyFrame)
                    {
                        needKeyFrame = false;
                        var b = new Bundle();
                        b.PutInt("request-sync", 0);                    // MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME
                        codec.SetParameters(b);
                    }

                    if (frame != null)
                    {
                        int index = codec.DequeueInputBuffer(10000);
                        if (index >= 0)
                        {
                            int size = Width * Height * 3 / 2;
                            bool filled = false;

                            if (useImageInput)
                            {
                                using (var image = codec.GetInputImage(index))
                                {
                                    if (image != null)
                                    {
                                        FillImageFromNv21(image, frame, Width, Height);
                                        filled = true;
                                    }
                                }
                            }

                            if (!filled)
                            {
                                if (convert == null || convert.Length != size)
                                    convert = new byte[size];
                                ConvertNv21(frame, convert, Width, Height, colorFormat);

                                var buf = GetInputBuffer(codec, index);
                                buf.Clear();
                                buf.Put(convert, 0, size);
                            }

                            codec.QueueInputBuffer(index, 0, size, pts, 0);
                        }
                    }

                    DrainVideo(codec, info);
                }
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
            finally
            {
                try { codec?.Stop(); } catch { }
                try { codec?.Release(); } catch { }
            }
        }

        MediaCodec CreateVideoEncoder(out bool useImageInput, out int colorFormat)
        {
            const string mime = "video/avc";
            useImageInput = false;
            colorFormat = COLOR_YUV420_SEMIPLANAR;

            MediaCodec codec = MediaCodec.CreateEncoderByType(mime);

            if (Build.VERSION.SdkInt >= BuildVersionCodes.Lollipop)
            {
                // API 21+: Flexible + GetInputImage → 기기별 YUV 레이아웃을 직접 맞춘다 (가장 호환성 좋음)
                useImageInput = true;
                colorFormat = COLOR_YUV420_FLEXIBLE;
            }
            else
            {
                colorFormat = PickBufferColorFormat(codec, mime);
            }

            try
            {
                codec.Configure(MakeVideoFormat(mime, colorFormat), null, null, MediaCodecConfigFlags.Encode);
            }
            catch (Exception) when (useImageInput)
            {
                // Flexible 를 거부하는 인코더: ByteBuffer + NV12/I420 로 재시도
                try { codec.Release(); } catch { }
                codec = MediaCodec.CreateEncoderByType(mime);
                useImageInput = false;
                colorFormat = PickBufferColorFormat(codec, mime);
                codec.Configure(MakeVideoFormat(mime, colorFormat), null, null, MediaCodecConfigFlags.Encode);
            }
            codec.Start();
            return codec;
        }

        MediaFormat MakeVideoFormat(string mime, int colorFormat)
        {
            var format = MediaFormat.CreateVideoFormat(mime, Width, Height);
            format.SetInteger(MediaFormat.KeyColorFormat, colorFormat);
            format.SetInteger(MediaFormat.KeyBitRate, Bitrate);
            format.SetInteger(MediaFormat.KeyFrameRate, Fps);
            format.SetInteger(MediaFormat.KeyIFrameInterval, KeyFrameIntervalSec);
            return format;
        }

        static int PickBufferColorFormat(MediaCodec codec, string mime)
        {
            bool hasSemi = false, hasPlanar = false;
            try
            {
                var caps = codec.CodecInfo.GetCapabilitiesForType(mime);
                foreach (int f in caps.ColorFormats)
                {
                    if (f == COLOR_YUV420_SEMIPLANAR) hasSemi = true;
                    if (f == COLOR_YUV420_PLANAR) hasPlanar = true;
                }
            }
            catch { }
            return (hasPlanar && !hasSemi) ? COLOR_YUV420_PLANAR : COLOR_YUV420_SEMIPLANAR;
        }

        void DrainVideo(MediaCodec codec, MediaCodec.BufferInfo info)
        {
            while (true)
            {
                int index = codec.DequeueOutputBuffer(info, 0);
                if (index == TRY_AGAIN_LATER)
                    break;
                if (index < 0)
                    continue;   // FORMAT_CHANGED / BUFFERS_CHANGED

                try
                {
                    if (info.Size > 0)
                    {
                        byte[] data = ReadOutput(codec, index, info);
                        int flags = (int)info.Flags;
                        if ((flags & CODEC_FLAG_CONFIG) != 0)
                            videoConfig = data;
                        else
                            EmitVideo(info.PresentationTimeUs, (flags & CODEC_FLAG_KEY) != 0, data);
                    }
                }
                finally
                {
                    codec.ReleaseOutputBuffer(index, false);
                }
            }
        }

        void EmitVideo(long pts, bool key, byte[] data)
        {
            var q = outQueue;
            if (q == null || q.IsAddingCompleted)
                return;

            // 네트워크가 못 따라가면 쌓아두지 말고 다음 키프레임부터 다시 (지연 누적 방지)
            if (q.Count > MAX_SEND_BACKLOG && !dropUntilKey)
            {
                dropUntilKey = true;
                needKeyFrame = true;
            }
            if (dropUntilKey && !key)
                return;

            try
            {
                if (key)
                {
                    dropUntilKey = false;
                    // 키프레임마다 코덱 설정을 같이 보낸다 → 중간에 들어온 시청자도 바로 디코딩 가능
                    if (videoConfig != null)
                        q.Add(MakeSample(0, pts, FLAG_CONFIG, videoConfig));
                    var ac = audioConfig;
                    if (ac != null)
                        q.Add(MakeSample(1, pts, FLAG_CONFIG, ac));
                }
                q.Add(MakeSample(0, pts, key ? FLAG_KEY : 0, data));
            }
            catch (InvalidOperationException) { }   // Stop 중
        }

        // =================================================================
        // Audio
        // =================================================================
        void StartAudioThread()
        {
            // 끄는 중이던 이전 스레드가 아직 정리 중이면 잠깐 기다린다 (켜기가 무시되지 않도록)
            if (audioThread != null && audioThread.IsAlive)
                audioThread.Join(500);
            if (audioThread != null && audioThread.IsAlive)
                return;
            int gen = generation;
            audioThread = new Thread(() => AudioLoop(gen)) { IsBackground = true, Name = "av-audio" };
            audioThread.Start();
        }

        void AudioLoop(int gen)
        {
            AudioRecord recorder = null;
            MediaCodec codec = null;
            try
            {
                int minBuf = AudioRecord.GetMinBufferSize(AudioSampleRate, ChannelIn.Mono, Android.Media.Encoding.Pcm16bit);
                if (minBuf <= 0)
                    return;

                recorder = new AudioRecord(AudioSource.Mic, AudioSampleRate, ChannelIn.Mono, Android.Media.Encoding.Pcm16bit, Math.Max(minBuf, 8192) * 2);
                if (recorder.State != Android.Media.State.Initialized)
                    return;

                var format = MediaFormat.CreateAudioFormat("audio/mp4a-latm", AudioSampleRate, 1);
                format.SetInteger(MediaFormat.KeyAacProfile, 2);           // AAC-LC
                format.SetInteger(MediaFormat.KeyBitRate, AudioBitrate);
                format.SetInteger(MediaFormat.KeyMaxInputSize, 4096);
                codec = MediaCodec.CreateEncoderByType("audio/mp4a-latm");
                codec.Configure(format, null, null, MediaCodecConfigFlags.Encode);
                codec.Start();

                recorder.StartRecording();

                var info = new MediaCodec.BufferInfo();
                byte[] pcm = new byte[2048];               // 1024 샘플 = AAC 1프레임
                long startUs = -1;
                long totalSamples = 0;

                while (Alive(gen) && audioEnabled && hasViewers)
                {
                    int n = recorder.Read(pcm, 0, pcm.Length);
                    if (n <= 0)
                        continue;

                    if (talkbackMuted)
                        continue;

                    OnAudioPcm?.Invoke(pcm, n);

                    // 샘플 수 기준 pts (지터 없음). 첫 청크 녹음에 걸린 시간만큼 앞당겨 영상 시계에 맞춘다
                    if (startUs < 0)
                        startUs = NowUs() - (n / 2) * 1000000L / AudioSampleRate;
                    long pts = startUs + totalSamples * 1000000L / AudioSampleRate;
                    totalSamples += n / 2;

                    int index = codec.DequeueInputBuffer(10000);
                    if (index >= 0)
                    {
                        var buf = GetInputBuffer(codec, index);
                        buf.Clear();
                        buf.Put(pcm, 0, n);
                        codec.QueueInputBuffer(index, 0, n, pts, 0);
                    }

                    while (true)
                    {
                        int outIndex = codec.DequeueOutputBuffer(info, 0);
                        if (outIndex == TRY_AGAIN_LATER)
                            break;
                        if (outIndex < 0)
                            continue;
                        try
                        {
                            if (info.Size > 0)
                            {
                                byte[] data = ReadOutput(codec, outIndex, info);
                                if (((int)info.Flags & CODEC_FLAG_CONFIG) != 0)
                                    audioConfig = data;
                                else
                                    EmitAudio(info.PresentationTimeUs, data);
                            }
                        }
                        finally
                        {
                            codec.ReleaseOutputBuffer(outIndex, false);
                        }
                    }
                }
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
            finally
            {
                try { recorder?.Stop(); } catch { }
                try { recorder?.Release(); } catch { }
                try { codec?.Stop(); } catch { }
                try { codec?.Release(); } catch { }
            }
        }

        void EmitAudio(long pts, byte[] data)
        {
            var q = outQueue;
            if (q == null || q.IsAddingCompleted || dropUntilKey)
                return;
            if (q.Count > MAX_SEND_BACKLOG * 4)
                return;
            try { q.Add(MakeSample(1, pts, 0, data)); }
            catch (InvalidOperationException) { }
        }

        // =================================================================
        // Send: 영상 1프레임 + 그 사이 음성 샘플들을 패킷 하나로
        // =================================================================
        void SendLoop(int gen)
        {
            var batch = new List<AV_SAMPLE>();
            var q = outQueue;
            try
            {
                while (Alive(gen) && !q.IsCompleted)
                {
                    AV_SAMPLE s;
                    if (!q.TryTake(out s, 100))
                        continue;

                    batch.Add(s);
                    int bytes = s.VarData.Length;
                    bool hasVideo = s.VarKind == 0 && (s.VarFlags & FLAG_CONFIG) == 0;
                    var deadline = DateTime.UtcNow.AddMilliseconds(40);     // 음성만 있을 때 묶는 최대 대기 (지연 줄이려고 80 → 40)

                    // 영상 프레임이 들어오거나 음성이 4개(약 93ms) 모일 때까지 조금 더 모은다
                    while (bytes < MAX_BATCH_BYTES)
                    {
                        int wait = hasVideo || batch.Count >= 4 ? 0 : (int)Math.Max(0, (deadline - DateTime.UtcNow).TotalMilliseconds);
                        if (!q.TryTake(out s, wait))
                            break;
                        batch.Add(s);
                        bytes += s.VarData.Length;
                        if (s.VarKind == 0 && (s.VarFlags & FLAG_CONFIG) == 0)
                            hasVideo = true;
                    }

                    eventRecorder.OnSamples(batch, Width, Height, Rotation);
                    NetProcess.SendAvFrame(batch, Width, Height, Rotation);
                    batch.Clear();
                }
            }
            catch (InvalidOperationException) { }   // CompleteAdding
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        // =================================================================
        // helpers
        // =================================================================
        static AV_SAMPLE MakeSample(int kind, long pts, int flags, byte[] data)
        {
            return new AV_SAMPLE
            {
                VarKind = kind,
                VarPts = pts,
                VarFlags = flags,
                VarData = ByteString.CopyFrom(data),
            };
        }

        static Java.Nio.ByteBuffer GetInputBuffer(MediaCodec codec, int index)
        {
            if (Build.VERSION.SdkInt >= BuildVersionCodes.Lollipop)
                return codec.GetInputBuffer(index);
#pragma warning disable CS0618
            return codec.GetInputBuffers()[index];
#pragma warning restore CS0618
        }

        internal static byte[] ReadOutput(MediaCodec codec, int index, MediaCodec.BufferInfo info)
        {
            Java.Nio.ByteBuffer buf;
            if (Build.VERSION.SdkInt >= BuildVersionCodes.Lollipop)
                buf = codec.GetOutputBuffer(index);
            else
#pragma warning disable CS0618
                buf = codec.GetOutputBuffers()[index];
#pragma warning restore CS0618

            byte[] data = new byte[info.Size];
            buf.Position(info.Offset);
            buf.Limit(info.Offset + info.Size);
            buf.Get(data);
            return data;
        }

        // NV21 = Y(w*h) + VU 인터리브(w*h/2)
        static void ConvertNv21(byte[] nv21, byte[] dst, int w, int h, int colorFormat)
        {
            int ySize = w * h;
            int quarter = ySize / 4;
            Buffer.BlockCopy(nv21, 0, dst, 0, ySize);

            if (colorFormat == COLOR_YUV420_PLANAR)
            {
                // I420: Y + U + V
                for (int i = 0; i < quarter; i++)
                {
                    dst[ySize + i] = nv21[ySize + i * 2 + 1];
                    dst[ySize + quarter + i] = nv21[ySize + i * 2];
                }
            }
            else
            {
                // NV12: Y + UV 인터리브
                for (int i = 0; i < quarter; i++)
                {
                    dst[ySize + i * 2] = nv21[ySize + i * 2 + 1];
                    dst[ySize + i * 2 + 1] = nv21[ySize + i * 2];
                }
            }
        }

        byte[] planeU, planeV;

        // API 21+ 인코더 입력 Image 에 rowStride/pixelStride 를 지켜 채운다
        void FillImageFromNv21(Image image, byte[] nv21, int w, int h)
        {
            var planes = image.GetPlanes();
            int ySize = w * h;

            // Y
            {
                var p = planes[0];
                var buf = p.Buffer;
                int rs = p.RowStride;
                if (rs == w)
                {
                    buf.Put(nv21, 0, ySize);
                }
                else
                {
                    for (int r = 0; r < h; r++)
                    {
                        buf.Position(r * rs);
                        buf.Put(nv21, r * w, w);
                    }
                }
            }

            // 크로마. NV21 원본: 짝수 = V(Cr), 홀수 = U(Cb)
            var pu = planes[1];
            var pv = planes[2];
            if (pu.PixelStride == 2 && pv.PixelStride == 2)
            {
                if (chromaLayout == 0)
                    chromaLayout = DetectChromaLayout(pu.Buffer, pv.Buffer);

                if (chromaLayout == 1)          // U 먼저 (NV12): U 평면에 U,V 인터리브로 한 번에
                {
                    FillChroma(pu, nv21, ySize, w, h, 1, true, ref planeU);
                    PutLast(pv, nv21, ySize, w, h, 0);
                    return;
                }
                if (chromaLayout == 2)          // V 먼저 (NV21)
                {
                    FillChroma(pv, nv21, ySize, w, h, 0, true, ref planeV);
                    PutLast(pu, nv21, ySize, w, h, 1);
                    return;
                }
            }

            // 분리된 평면 (I420 등)
            FillChroma(pu, nv21, ySize, w, h, 1, false, ref planeU);
            FillChroma(pv, nv21, ySize, w, h, 0, false, ref planeV);
        }

        // 0 = 미확인, 1 = U 가 앞(NV12), 2 = V 가 앞(NV21), 3 = 겹치지 않음
        int chromaLayout;

        static int DetectChromaLayout(Java.Nio.ByteBuffer u, Java.Nio.ByteBuffer v)
        {
            u.Put(0, unchecked((sbyte)0x11));
            u.Put(1, unchecked((sbyte)0x22));
            if (v.Get(0) == unchecked((sbyte)0x22))
                return 1;
            if (v.Remaining() > 1 && v.Get(1) == unchecked((sbyte)0x11))
                return 2;
            return 3;
        }

        // interleave = true : 같은 메모리를 공유하는 상대 성분(같은 쌍)을 사이 바이트에 같이 쓴다
        static void FillChroma(Image.Plane p, byte[] nv21, int ySize, int w, int h, int srcOffset, bool interleave, ref byte[] scratch)
        {
            var buf = p.Buffer;
            int rs = p.RowStride;
            int ps = p.PixelStride;
            int len = buf.Remaining();
            if (scratch == null || scratch.Length != len)
                scratch = new byte[len];

            int cw = w / 2, ch = h / 2;
            int other = 1 - srcOffset;
            for (int r = 0; r < ch; r++)
            {
                int dstRow = r * rs;
                int srcRow = ySize + r * w;          // NV21 크로마 한 줄 = w 바이트 (VU 쌍 w/2 개)
                for (int c = 0; c < cw; c++)
                {
                    int d = dstRow + c * ps;
                    if (d >= len)
                        break;
                    int s = srcRow + c * 2;
                    scratch[d] = nv21[s + srcOffset];
                    if (interleave && d + 1 < len)
                        scratch[d + 1] = nv21[s + other];
                }
            }
            buf.Put(scratch, 0, len);
        }

        // 인터리브로 쓸 때 앞 평면 버퍼 끝에서 잘리는 마지막 1바이트를 뒤 평면으로 보충
        static void PutLast(Image.Plane p, byte[] nv21, int ySize, int w, int h, int srcOffset)
        {
            var buf = p.Buffer;
            int d = (h / 2 - 1) * p.RowStride + (w / 2 - 1) * p.PixelStride;
            if (d < buf.Remaining())
                buf.Put(d, unchecked((sbyte)nv21[ySize + (h / 2 - 1) * w + (w / 2 - 1) * 2 + srcOffset]));
        }
    }
}
