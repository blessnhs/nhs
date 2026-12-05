using System;
using System.Collections.Generic;
using System.IO;
using Android.Content;
using Android.Media;
using Android.OS;
using Android.Provider;
using Java.Nio;

namespace CCA.Droid
{
    public sealed class RecordingResult
    {
        public bool Saved { get; init; }
        public string DisplayPath { get; init; }
        public string ErrorMessage { get; init; }
    }

    /// <summary>
    /// 시청자 화면에서 수신 중인 H.264 + AAC 스트림을 재인코딩 없이 MP4(MediaMuxer)로 저장한다.
    /// - Android 10(API 29)+: MediaStore Movies/CCA (갤러리에서 바로 확인 가능, 추가 권한 불필요)
    /// - Android 7~9(API 24~28): 앱 전용 외부 Movies/CCA 디렉터리
    /// </summary>
    public sealed class AvStreamRecorder
    {
        const int KIND_VIDEO = 0;
        const int KIND_AUDIO = 1;
        const int FLAG_KEY = 1;
        const int FLAG_CONFIG = 2;
        const long AudioWaitMaxMs = 1200; // 마이크 꺼짐 상태에서도 녹화가 멈추지 않도록 오디오 설정 대기 상한

        readonly object sync = new object();
        readonly Context context;
        readonly int orientationHint;
        readonly long createdAtMs;

        MediaMuxer muxer;
        ParcelFileDescriptor pfd;
        Android.Net.Uri mediaUri;
        string filePath;
        string displayPath;

        int videoTrack = -1;
        int audioTrack = -1;
        bool muxerStarted;
        bool stopped;
        bool formatError;

        int width;
        int height;
        byte[] videoCsd;
        byte[] audioCsd;
        int sampleRate = 44100;
        int channels = 1;

        bool waitingKeyFrame = true;
        long basePtsUs = long.MinValue;
        long lastVideoPtsUs = -1;
        long lastAudioPtsUs = -1;
        long writtenSamples;

        /// 스트림 해상도/SPS-PPS 변경 또는 저장 오류로 자동 종료될 때 호출
        public event Action<RecordingResult> StoppedUnexpectedly;

        public DateTime StartedAtUtc { get; } = DateTime.UtcNow;
        public bool IsActive { get { lock (sync) return !stopped; } }

        public AvStreamRecorder(
            Context appContext,
            int initialWidth,
            int initialHeight,
            int rotationDegrees,
            byte[] initialVideoCsd,
            byte[] initialAudioCsd,
            int initialSampleRate,
            int initialChannels)
        {
            context = appContext.ApplicationContext ?? appContext;
            width = initialWidth;
            height = initialHeight;
            orientationHint = NormalizeOrientation(rotationDegrees);
            videoCsd = initialVideoCsd != null ? (byte[])initialVideoCsd.Clone() : null;
            audioCsd = initialAudioCsd != null ? (byte[])initialAudioCsd.Clone() : null;
            if (initialSampleRate > 0) sampleRate = initialSampleRate;
            if (initialChannels > 0) channels = initialChannels;
            createdAtMs = System.Environment.TickCount64;

            OpenOutput();
        }

        void OpenOutput()
        {
            string fileName = $"CCA_{DateTime.Now:yyyyMMdd_HHmmss}.mp4";

            if (OperatingSystem.IsAndroidVersionAtLeast(29))
            {
                var values = new ContentValues();
                values.Put(MediaStore.IMediaColumns.DisplayName, fileName);
                values.Put(MediaStore.IMediaColumns.MimeType, "video/mp4");
                values.Put(MediaStore.IMediaColumns.RelativePath, Path.Combine(Android.OS.Environment.DirectoryMovies, "CCA"));
                values.Put(MediaStore.IMediaColumns.IsPending, 1);

                var resolver = context.ContentResolver ?? throw new InvalidOperationException("ContentResolver를 사용할 수 없습니다.");
                mediaUri = resolver.Insert(MediaStore.Video.Media.ExternalContentUri, values)
                    ?? throw new IOException("MP4 저장 항목을 생성할 수 없습니다.");

                pfd = resolver.OpenFileDescriptor(mediaUri, "w")
                    ?? throw new IOException("MP4 파일 디스크립터를 열 수 없습니다.");

                muxer = new MediaMuxer(pfd.FileDescriptor, MuxerOutputType.Mpeg4);
                displayPath = $"Movies/CCA/{fileName}";
            }
            else
            {
                var baseDir = context.GetExternalFilesDir(Android.OS.Environment.DirectoryMovies) ?? context.FilesDir;
                string dir = Path.Combine(baseDir.AbsolutePath, "CCA");
                Directory.CreateDirectory(dir);
                filePath = Path.Combine(dir, fileName);
                muxer = new MediaMuxer(filePath, MuxerOutputType.Mpeg4);
                displayPath = $"CCA/{fileName}";
            }

            muxer.SetOrientationHint(orientationHint);
        }

        public void OnVideoFormat(int w, int h)
        {
            lock (sync)
            {
                if (stopped)
                    return;
                if (!muxerStarted && w > 0 && h > 0)
                {
                    width = w;
                    height = h;
                }
            }
        }

        public void OnVideoConfig(byte[] csd)
        {
            if (csd == null || csd.Length == 0)
                return;

            RecordingResult autoResult = null;
            lock (sync)
            {
                if (stopped)
                    return;

                if (!muxerStarted)
                {
                    videoCsd = (byte[])csd.Clone();
                    return;
                }

                // 녹화 도중 카메라 전환 등으로 SPS/PPS가 바뀌면 기존 파일이 깨지지 않도록 안전 종료
                if (videoCsd != null && !SameBytes(videoCsd, csd))
                {
                    autoResult = FinishLocked("카메라 설정이 변경되어 저장을 종료했습니다.");
                }
            }

            if (autoResult != null)
                StoppedUnexpectedly?.Invoke(autoResult);
        }

        public void OnAudioConfig(byte[] csd, int sr, int ch)
        {
            if (csd == null || csd.Length == 0)
                return;

            lock (sync)
            {
                if (stopped || muxerStarted)
                    return;
                audioCsd = (byte[])csd.Clone();
                if (sr > 0) sampleRate = sr;
                if (ch > 0) channels = ch;
            }
        }

        public void OnSample(AV_SAMPLE sample)
        {
            if (sample == null || (sample.VarFlags & FLAG_CONFIG) != 0)
                return;

            RecordingResult autoResult = null;
            lock (sync)
            {
                if (stopped || muxer == null)
                    return;

                try
                {
                    if (!muxerStarted)
                    {
                        if (!TryStartMuxerLocked(sample))
                            return;
                    }

                    if (sample.VarKind == KIND_VIDEO)
                        WriteVideoLocked(sample);
                    else if (sample.VarKind == KIND_AUDIO)
                        WriteAudioLocked(sample);
                }
                catch (Exception ex)
                {
                    formatError = true;
                    autoResult = FinishLocked($"저장 중 오류가 발생했습니다: {ex.Message}");
                }
            }

            if (autoResult != null)
                StoppedUnexpectedly?.Invoke(autoResult);
        }

        bool TryStartMuxerLocked(AV_SAMPLE sample)
        {
            // 반드시 비디오 설정(SPS/PPS)과 첫 키프레임이 준비된 시점에 시작
            if (videoCsd == null || width <= 0 || height <= 0)
                return false;

            if (sample.VarKind != KIND_VIDEO || (sample.VarFlags & FLAG_KEY) == 0)
                return false;

            // 오디오 설정이 아직 안 왔다면 짧은 대기 창(마이크 켜짐 시 AudioSpecificConfig 수신 대기)
            if (audioCsd == null && System.Environment.TickCount64 - createdAtMs < AudioWaitMaxMs)
                return false;

            var videoFormat = MediaFormat.CreateVideoFormat("video/avc", width, height);
            var nals = AvStreamPlayer.SplitAnnexB(videoCsd);
            if (nals.Count >= 2)
            {
                videoFormat.SetByteBuffer("csd-0", ByteBuffer.Wrap(nals[0]));
                videoFormat.SetByteBuffer("csd-1", ByteBuffer.Wrap(nals[1]));
            }
            else if (nals.Count == 1)
            {
                videoFormat.SetByteBuffer("csd-0", ByteBuffer.Wrap(nals[0]));
            }
            else
            {
                videoFormat.SetByteBuffer("csd-0", ByteBuffer.Wrap(videoCsd));
            }
            videoTrack = muxer.AddTrack(videoFormat);

            if (audioCsd != null && audioCsd.Length > 0)
            {
                var audioFormat = MediaFormat.CreateAudioFormat("audio/mp4a-latm", sampleRate, channels);
                audioFormat.SetByteBuffer("csd-0", ByteBuffer.Wrap(audioCsd));
                audioFormat.SetInteger(MediaFormat.KeyAacProfile, 2); // AAC-LC
                audioTrack = muxer.AddTrack(audioFormat);
            }

            muxer.Start();
            muxerStarted = true;
            waitingKeyFrame = false;
            basePtsUs = sample.VarPts;
            lastVideoPtsUs = -1;
            lastAudioPtsUs = -1;
            return true;
        }

        void WriteVideoLocked(AV_SAMPLE sample)
        {
            if (videoTrack < 0)
                return;

            if (waitingKeyFrame)
            {
                if ((sample.VarFlags & FLAG_KEY) == 0)
                    return;
                waitingKeyFrame = false;
                if (basePtsUs == long.MinValue)
                    basePtsUs = sample.VarPts;
            }

            byte[] data = sample.VarData.ToByteArray();
            if (data.Length == 0)
                return;

            long ptsUs = sample.VarPts - basePtsUs;
            if (ptsUs < 0)
                ptsUs = lastVideoPtsUs + 1;
            else if (ptsUs <= lastVideoPtsUs)
                ptsUs = lastVideoPtsUs + 1;
            lastVideoPtsUs = ptsUs;

            var info = new MediaCodec.BufferInfo
            {
                Offset = 0,
                Size = data.Length,
                PresentationTimeUs = ptsUs,
                Flags = (sample.VarFlags & FLAG_KEY) != 0 ? MediaCodecBufferFlags.KeyFrame : MediaCodecBufferFlags.None
            };

            muxer.WriteSampleData(videoTrack, ByteBuffer.Wrap(data), info);
            writtenSamples++;
        }

        void WriteAudioLocked(AV_SAMPLE sample)
        {
            if (audioTrack < 0 || basePtsUs == long.MinValue)
                return;

            long ptsUs = sample.VarPts - basePtsUs;
            if (ptsUs < 0)
                return; // 첫 키프레임 이전 오디오는 스킵

            byte[] data = sample.VarData.ToByteArray();
            if (data.Length == 0)
                return;

            if (ptsUs <= lastAudioPtsUs)
                ptsUs = lastAudioPtsUs + 1;
            lastAudioPtsUs = ptsUs;

            var info = new MediaCodec.BufferInfo
            {
                Offset = 0,
                Size = data.Length,
                PresentationTimeUs = ptsUs,
                Flags = MediaCodecBufferFlags.None
            };

            muxer.WriteSampleData(audioTrack, ByteBuffer.Wrap(data), info);
            writtenSamples++;
        }

        public RecordingResult Stop()
        {
            lock (sync)
            {
                return FinishLocked(null);
            }
        }

        RecordingResult FinishLocked(string reason)
        {
            if (stopped)
                return new RecordingResult { Saved = false, DisplayPath = displayPath, ErrorMessage = reason };

            stopped = true;
            bool ok = false;

            if (muxer != null)
            {
                if (muxerStarted && writtenSamples > 0)
                {
                    try
                    {
                        muxer.Stop();
                        ok = true;
                    }
                    catch (Exception ex)
                    {
                        ok = false;
                        reason ??= $"저장 마무리 실패: {ex.Message}";
                    }
                }

                try { muxer.Release(); } catch { }
                muxer = null;
            }

            if (pfd != null)
            {
                try { pfd.Close(); } catch { }
                try { pfd.Dispose(); } catch { }
                pfd = null;
            }

            if (mediaUri != null)
            {
                var resolver = context.ContentResolver;
                if (ok)
                {
                    try
                    {
                        if (OperatingSystem.IsAndroidVersionAtLeast(29))
                        {
                            var done = new ContentValues();
                            done.Put(MediaStore.IMediaColumns.IsPending, 0);
                            resolver?.Update(mediaUri, done, null, null);
                        }
                    }
                    catch { }
                }
                else
                {
                    try { resolver?.Delete(mediaUri, null, null); } catch { }
                }
                mediaUri = null;
            }
            else if (!string.IsNullOrEmpty(filePath) && !ok)
            {
                try { if (File.Exists(filePath)) File.Delete(filePath); } catch { }
            }

            return new RecordingResult
            {
                Saved = ok && !formatError,
                DisplayPath = ok ? displayPath : null,
                ErrorMessage = ok ? reason : (reason ?? "저장된 영상이 없습니다.")
            };
        }

        static int NormalizeOrientation(int degrees)
        {
            int d = ((degrees % 360) + 360) % 360;
            return d switch
            {
                90 or 180 or 270 => d,
                _ => 0
            };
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
    }
}
