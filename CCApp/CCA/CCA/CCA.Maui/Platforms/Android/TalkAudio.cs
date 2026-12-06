using System;
using System.Threading;
using Android;
using Android.App;
using Android.Content.PM;
using Android.Media;
using AndroidX.Core.Content;
using DependencyHelper.Droid;

namespace CCA.Droid
{
    /// <summary>
    /// 시청자 → 카메라 양방향 음성(말하기) 송신기.
    /// 16kHz 모노 16-bit PCM 을 40ms(1280바이트) 단위로 읽어 TALK_AUDIO_REQ 로 전송한다.
    /// </summary>
    public sealed class TalkAudioSender
    {
        public const int SampleRate = 16000;
        private const int ChunkBytes = 1280; // 16kHz * 2B * 40ms

        private readonly object sync = new();
        private volatile bool running;
        private long targetPlayerId;
        private Thread thread;

        public bool IsTalking => running;

        public bool Start(long cameraPlayerId, out string error)
        {
            error = null;
            lock (sync)
            {
                if (running)
                    return true;

                if (cameraPlayerId <= 0)
                {
                    error = "카메라 연결이 준비되지 않았습니다.";
                    return false;
                }

                if (ContextCompat.CheckSelfPermission(Android.App.Application.Context, Manifest.Permission.RecordAudio) != Permission.Granted)
                {
                    error = "마이크 권한이 필요합니다.";
                    return false;
                }

                targetPlayerId = cameraPlayerId;
                running = true;
                thread = new Thread(CaptureLoop) { IsBackground = true, Name = "talk-send" };
                thread.Start();
                return true;
            }
        }

        public void Stop()
        {
            Thread worker;
            long target;
            bool wasRunning;
            lock (sync)
            {
                wasRunning = running;
                running = false;
                worker = thread;
                thread = null;
                target = targetPlayerId;
            }

            if (worker != null && worker != Thread.CurrentThread)
            {
                try { worker.Join(400); } catch { }
            }

            if (wasRunning && target > 0)
            {
                try { NetProcess.SendTalkAudio(target, SampleRate, Array.Empty<byte>(), end: true); } catch { }
            }
        }

        private void CaptureLoop()
        {
            AudioRecord recorder = null;
            try
            {
                int minBuf = AudioRecord.GetMinBufferSize(SampleRate, ChannelIn.Mono, Encoding.Pcm16bit);
                int bufSize = Math.Max(minBuf * 2, ChunkBytes * 4);

                recorder = CreateRecorder(AudioSource.VoiceCommunication, bufSize)
                    ?? CreateRecorder(AudioSource.Mic, bufSize);

                if (recorder == null)
                {
                    running = false;
                    return;
                }

                recorder.StartRecording();
                byte[] pcm = new byte[ChunkBytes];

                while (running)
                {
                    int read = recorder.Read(pcm, 0, pcm.Length);
                    if (read <= 0)
                        continue;

                    byte[] payload;
                    if (read == pcm.Length)
                    {
                        payload = pcm;
                    }
                    else
                    {
                        payload = new byte[read];
                        Buffer.BlockCopy(pcm, 0, payload, 0, read);
                    }

                    NetProcess.SendTalkAudio(targetPlayerId, SampleRate, payload, end: false);
                }
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
            finally
            {
                running = false;
                try { recorder?.Stop(); } catch { }
                try { recorder?.Release(); } catch { }
            }
        }

        private static AudioRecord CreateRecorder(AudioSource source, int bufSize)
        {
            try
            {
                var r = new AudioRecord(source, SampleRate, ChannelIn.Mono, Encoding.Pcm16bit, bufSize);
                if (r.State == Android.Media.State.Initialized)
                    return r;
                r.Release();
            }
            catch
            {
            }
            return null;
        }
    }

    /// <summary>
    /// 카메라 측 양방향 음성(말하기) 수신/스피커 재생기.
    /// 시청자 음성이 재생되는 동안 onTalkingChanged(true) 를 호출해 카메라 마이크 송신을 일시 음소거한다(하울링 방지).
    /// </summary>
    public sealed class TalkAudioPlayer
    {
        private const int IdleReleaseMs = 450;

        private readonly object sync = new();
        private volatile bool running;
        private Thread thread;
        private Action<bool> onTalkingChanged;

        public void Start(Action<bool> talkingChangedCallback)
        {
            lock (sync)
            {
                if (running)
                    return;

                onTalkingChanged = talkingChangedCallback;
                while (NetProcess.TalkQueue.TryDequeue(out _)) { }
                running = true;
                thread = new Thread(PlaybackLoop) { IsBackground = true, Name = "talk-play" };
                thread.Start();
            }
        }

        public void Stop()
        {
            Thread worker;
            Action<bool> cb;
            lock (sync)
            {
                running = false;
                worker = thread;
                thread = null;
                cb = onTalkingChanged;
            }

            if (worker != null && worker != Thread.CurrentThread)
            {
                try { worker.Join(400); } catch { }
            }

            while (NetProcess.TalkQueue.TryDequeue(out _)) { }
            try { cb?.Invoke(false); } catch { }
        }

        private void PlaybackLoop()
        {
            AudioTrack track = null;
            int currentRate = 0;
            bool talking = false;
            long lastAudioMs = 0;

            void SetTalking(bool active)
            {
                if (talking == active)
                    return;
                talking = active;
                try { onTalkingChanged?.Invoke(active); } catch { }
            }

            try
            {
                while (running)
                {
                    if (NetProcess.TalkQueue.TryDequeue(out var pkt))
                    {
                        if (pkt == null)
                            continue;

                        if (pkt.VarEnd)
                        {
                            ReleaseTrack(ref track);
                            currentRate = 0;
                            SetTalking(false);
                            continue;
                        }

                        var data = pkt.VarData;
                        if (data == null || data.Length == 0)
                            continue;

                        int rate = pkt.VarSampleRate > 0 ? pkt.VarSampleRate : TalkAudioSender.SampleRate;
                        if (track == null || currentRate != rate)
                        {
                            ReleaseTrack(ref track);
                            track = CreateTrack(rate);
                            currentRate = track != null ? rate : 0;
                        }

                        if (track != null)
                        {
                            SetTalking(true);
                            lastAudioMs = Environment.TickCount64;
                            byte[] pcm = data.ToByteArray();
                            track.Write(pcm, 0, pcm.Length);
                        }
                        continue;
                    }

                    if (talking && Environment.TickCount64 - lastAudioMs >= IdleReleaseMs)
                    {
                        ReleaseTrack(ref track);
                        currentRate = 0;
                        SetTalking(false);
                    }

                    Thread.Sleep(10);
                }
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
            finally
            {
                ReleaseTrack(ref track);
                SetTalking(false);
            }
        }

        private static AudioTrack CreateTrack(int sampleRate)
        {
            try
            {
                int minBuf = AudioTrack.GetMinBufferSize(sampleRate, ChannelOut.Mono, Encoding.Pcm16bit);
#pragma warning disable CA1422
                var track = new AudioTrack(Android.Media.Stream.Music, sampleRate, ChannelOut.Mono, Encoding.Pcm16bit,
                    Math.Max(minBuf * 2, 4096), AudioTrackMode.Stream);
#pragma warning restore CA1422
                if (track.State == AudioTrackState.Initialized)
                {
                    track.Play();
                    return track;
                }
                track.Release();
            }
            catch
            {
            }
            return null;
        }

        private static void ReleaseTrack(ref AudioTrack track)
        {
            if (track == null)
                return;
            try { track.Pause(); track.Flush(); track.Stop(); } catch { }
            try { track.Release(); } catch { }
            track = null;
        }
    }
}
