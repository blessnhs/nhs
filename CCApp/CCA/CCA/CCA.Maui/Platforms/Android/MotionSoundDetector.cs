using System;
using System.Threading;
using Android;
using Android.Content.PM;
using Android.Media;
using AndroidX.Core.Content;
using Environment = System.Environment;

namespace CCA.Droid
{
    /// <summary>
    /// 카메라 기기 로컬 움직임·소리 감지 엔진 (프리미엄 전용).
    ///  - 움직임: Y(휘도) 평면에서 16×12(192픽셀) 격자만 0.5초 간격으로 샘플링해 CPU 부하 최소화
    ///  - 소리: 16-bit PCM RMS 에너지로 연속 2청크 이상 큰 소리 감지 (시청자 없을 때만 자체 AudioRecord 사용)
    /// </summary>
    public sealed class MotionSoundDetector
    {
        private const int GridCols = 16;
        private const int GridRows = 12;
        private const int GridTotal = GridCols * GridRows;
        private const int MotionSampleIntervalMs = 500;
        private const int MotionPixelDeltaThreshold = 22;
        private const int MotionChangedCellsThreshold = 24;
        private const int MotionMadThreshold = 14;
        private const int SoundLevelThreshold = 35;
        private const int SoundConsecutiveRequired = 2;
        private const int AlertCooldownMs = 30_000;
        private const int SoundSampleRate = 16000;

        private readonly object soundLock = new();
        private readonly byte[] prevGrid = new byte[GridTotal];
        private readonly byte[] currGrid = new byte[GridTotal];

        private volatile bool enabled;
        private volatile bool hasViewers;
        private volatile bool soundLoopRunning;
        private Thread soundThread;

        private long lastMotionSampleMs;
        private long lastMotionAlertMs;
        private long lastSoundAlertMs;
        private int motionWarmupCount;
        private int soundConsecutiveHits;

        public Action<AlertEventType, int> OnDetected;

        public bool Enabled => enabled;

        public void SetEnabled(bool on)
        {
            if (enabled == on)
                return;

            enabled = on;
            motionWarmupCount = 0;
            soundConsecutiveHits = 0;

            if (on)
                SyncIdleSoundMonitor();
            else
                StopIdleSoundMonitor();
        }

        public void SetHasViewers(bool viewersActive)
        {
            if (hasViewers == viewersActive)
                return;

            hasViewers = viewersActive;
            SyncIdleSoundMonitor();
        }

        public void Stop()
        {
            enabled = false;
            StopIdleSoundMonitor();
        }

        /// <summary>Camera2 Y(휘도) 평면에서 0.5초마다 움직임을 검사한다.</summary>
        public void FeedLuma(byte[] yBuf, int yLen, int width, int height, int rowStride, int pixelStride)
        {
            if (!enabled || yBuf == null || width <= 0 || height <= 0)
                return;

            long now = Environment.TickCount64;
            if (now - lastMotionSampleMs < MotionSampleIntervalMs)
                return;
            lastMotionSampleMs = now;

            int idx = 0;
            for (int r = 0; r < GridRows; r++)
            {
                int y = (r * height) / GridRows + height / (GridRows * 2);
                if (y >= height) y = height - 1;
                int rowStart = y * rowStride;
                for (int c = 0; c < GridCols; c++)
                {
                    int x = (c * width) / GridCols + width / (GridCols * 2);
                    if (x >= width) x = width - 1;
                    int src = rowStart + x * pixelStride;
                    currGrid[idx++] = src < yLen ? yBuf[src] : (byte)0;
                }
            }

            if (motionWarmupCount < 4)
            {
                Buffer.BlockCopy(currGrid, 0, prevGrid, 0, GridTotal);
                motionWarmupCount++;
                return;
            }

            int totalDiff = 0;
            int changedCells = 0;
            for (int i = 0; i < GridTotal; i++)
            {
                int d = Math.Abs(currGrid[i] - prevGrid[i]);
                totalDiff += d;
                if (d >= MotionPixelDeltaThreshold)
                    changedCells++;
                prevGrid[i] = currGrid[i];
            }

            int mad = totalDiff / GridTotal;
            if (changedCells >= MotionChangedCellsThreshold && mad >= MotionMadThreshold)
            {
                if (now - lastMotionAlertMs >= AlertCooldownMs)
                {
                    lastMotionAlertMs = now;
                    int level = Math.Clamp(changedCells * 100 / GridTotal, 15, 100);
                    OnDetected?.Invoke(AlertEventType.AlertMotion, level);
                }
            }
        }

        /// <summary>16-bit LE 모노 PCM 청크에서 큰 소리를 검사한다.</summary>
        public void FeedPcm(byte[] pcm, int byteLength)
        {
            if (!enabled || pcm == null || byteLength < 4)
                return;

            int sampleCount = byteLength / 2;
            double sumSq = 0;
            for (int i = 0; i < sampleCount; i++)
            {
                short sample = (short)(pcm[i * 2] | (pcm[i * 2 + 1] << 8));
                sumSq += (double)sample * sample;
            }

            double rms = Math.Sqrt(sumSq / sampleCount);
            int level = Math.Clamp((int)(rms / 120.0), 0, 100);

            if (level >= SoundLevelThreshold)
            {
                soundConsecutiveHits++;
                if (soundConsecutiveHits >= SoundConsecutiveRequired)
                {
                    soundConsecutiveHits = 0;
                    long now = Environment.TickCount64;
                    if (now - lastSoundAlertMs >= AlertCooldownMs)
                    {
                        lastSoundAlertMs = now;
                        OnDetected?.Invoke(AlertEventType.AlertSound, level);
                    }
                }
            }
            else
            {
                soundConsecutiveHits = 0;
            }
        }

        private void SyncIdleSoundMonitor()
        {
            // 시청자가 접속 중이면 AvStreamSender 가 마이크를 사용하므로 자체 감시 스레드를 멈춘다
            if (enabled && !hasViewers)
                StartIdleSoundMonitor();
            else
                StopIdleSoundMonitor();
        }

        private void StartIdleSoundMonitor()
        {
            lock (soundLock)
            {
                if (soundLoopRunning)
                    return;

                if (ContextCompat.CheckSelfPermission(Android.App.Application.Context, Manifest.Permission.RecordAudio) != Permission.Granted)
                    return;

                soundLoopRunning = true;
                soundThread = new Thread(IdleSoundLoop) { IsBackground = true, Name = "alert-sound" };
                soundThread.Start();
            }
        }

        private void StopIdleSoundMonitor()
        {
            Thread worker;
            lock (soundLock)
            {
                soundLoopRunning = false;
                worker = soundThread;
                soundThread = null;
            }

            if (worker != null && worker != Thread.CurrentThread)
            {
                try { worker.Join(400); } catch { }
            }
        }

        private void IdleSoundLoop()
        {
            AudioRecord recorder = null;
            try
            {
                int minBuf = AudioRecord.GetMinBufferSize(SoundSampleRate, ChannelIn.Mono, Encoding.Pcm16bit);
                recorder = new AudioRecord(AudioSource.Mic, SoundSampleRate, ChannelIn.Mono, Encoding.Pcm16bit,
                    Math.Max(minBuf * 2, 4096));
                if (recorder.State != Android.Media.State.Initialized)
                    return;

                recorder.StartRecording();
                byte[] buf = new byte[3200]; // 100ms @ 16kHz mono

                while (soundLoopRunning && enabled && !hasViewers)
                {
                    int n = recorder.Read(buf, 0, buf.Length);
                    if (n > 0)
                        FeedPcm(buf, n);
                }
            }
            catch
            {
            }
            finally
            {
                soundLoopRunning = false;
                try { recorder?.Stop(); } catch { }
                try { recorder?.Release(); } catch { }
            }
        }
    }
}
