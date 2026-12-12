using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Android.Media;
using Java.Nio;
using AndroidApp = Android.App.Application;
using Environment = System.Environment;

namespace CCA.Droid
{
    /// <summary>
    /// 움직임/소리 감지 이벤트 발생 시 AvStreamSender 가 인코딩한 H.264+AAC 스트림을
    /// 재인코딩 없이 15초 MP4 클립으로 자동 저장하고 EventHistoryStore 에 등록한다.
    /// </summary>
    internal sealed class EventClipRecorder
    {
        private const int KindVideo = 0;
        private const int KindAudio = 1;
        private const int FlagKey = 1;
        private const int FlagConfig = 2;
        private const long ClipDurationMs = 15_000;
        private const long MaxExtendedClipMs = 30_000;
        private const int MaxStoredClips = 40;

        private readonly object sync = new();
        private MediaMuxer muxer;
        private string currentPath;
        private string currentCamName;
        private AlertEventType currentType;
        private int currentLevel;
        private long clipStartMs;
        private long clipDeadlineMs;

        private int width;
        private int height;
        private int rotation;
        private byte[] videoCsd;
        private byte[] audioCsd;
        private int videoTrack = -1;
        private int audioTrack = -1;
        private bool muxerStarted;
        private bool waitingKey = true;
        private long basePtsUs = long.MinValue;
        private long lastVideoPtsUs = -1;
        private long lastAudioPtsUs = -1;
        private long writtenSamples;
        private volatile bool recording;

        public bool IsRecording => recording;

        public static string ClipsDirectory
        {
            get
            {
                var ctx = AndroidApp.Context;
                var baseDir = ctx?.GetExternalFilesDir(Android.OS.Environment.DirectoryMovies) ?? ctx?.FilesDir;
                string dir = Path.Combine(baseDir?.AbsolutePath ?? FileSystem.AppDataDirectory, "CCA_Events");
                Directory.CreateDirectory(dir);
                return dir;
            }
        }

        public void Trigger(AlertEventType type, int level, string camName, int w, int h, int rot, byte[] vCsd, byte[] aCsd)
        {
            long now = Environment.TickCount64;
            lock (sync)
            {
                if (vCsd != null && vCsd.Length > 0)
                    videoCsd = (byte[])vCsd.Clone();
                if (aCsd != null && aCsd.Length > 0)
                    audioCsd = (byte[])aCsd.Clone();

                if (recording)
                {
                    // 녹화 중 추가 감지 시 최대 30초까지 자연 연장
                    clipDeadlineMs = Math.Min(clipStartMs + MaxExtendedClipMs, now + ClipDurationMs);
                    return;
                }

                try
                {
                    PruneOldClipsLocked();
                    string tag = type == AlertEventType.AlertSound ? "SOUND" : "MOTION";
                    string fileName = $"EVT_{DateTime.Now:yyyyMMdd_HHmmss}_{tag}_{level}.mp4";
                    currentPath = Path.Combine(ClipsDirectory, fileName);
                    currentCamName = string.IsNullOrWhiteSpace(camName) ? (DeviceInfo.Model ?? "카메라") : camName;
                    currentType = type;
                    currentLevel = level;
                    width = w;
                    height = h;
                    rotation = ((rot % 360) + 360) % 360;
                    if (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270)
                        rotation = 0;

                    muxer = new MediaMuxer(currentPath, MuxerOutputType.Mpeg4);
                    muxer.SetOrientationHint(rotation);
                    videoTrack = -1;
                    audioTrack = -1;
                    muxerStarted = false;
                    waitingKey = true;
                    basePtsUs = long.MinValue;
                    lastVideoPtsUs = -1;
                    lastAudioPtsUs = -1;
                    writtenSamples = 0;
                    clipStartMs = now;
                    clipDeadlineMs = now + ClipDurationMs;
                    recording = true;
                }
                catch (Exception ex)
                {
                    ErrorReporter.Report("EventClip", ex, "Trigger");
                    CleanupLocked(keepFile: false);
                }
            }
        }

        public void OnSamples(IList<AV_SAMPLE> samples, int w, int h, int rot)
        {
            if (samples == null || samples.Count == 0)
                return;

            lock (sync)
            {
                foreach (var s in samples)
                {
                    if ((s.VarFlags & FlagConfig) != 0 && s.VarData.Length > 0)
                    {
                        if (s.VarKind == KindVideo)
                            videoCsd = s.VarData.ToByteArray();
                        else if (s.VarKind == KindAudio)
                            audioCsd = s.VarData.ToByteArray();
                    }
                }

                if (!recording || muxer == null)
                    return;

                if (w > 0 && h > 0)
                {
                    width = w;
                    height = h;
                }

                long now = Environment.TickCount64;
                if (now >= clipDeadlineMs)
                {
                    FinishLocked();
                    return;
                }

                try
                {
                    if (!muxerStarted)
                    {
                        if (videoCsd == null || width <= 0 || height <= 0)
                            return;
                        if (audioCsd == null && now - clipStartMs < 1000)
                            return;

                        StartMuxerLocked();
                        if (!muxerStarted)
                            return;
                    }

                    foreach (var s in samples)
                    {
                        if ((s.VarFlags & FlagConfig) != 0 || s.VarData.Length == 0)
                            continue;

                        if (s.VarKind == KindVideo && videoTrack >= 0)
                        {
                            bool isKey = (s.VarFlags & FlagKey) != 0;
                            if (waitingKey)
                            {
                                if (!isKey)
                                    continue;
                                waitingKey = false;
                                basePtsUs = s.VarPts;
                            }
                            long pts = Math.Max(0, s.VarPts - basePtsUs);
                            if (pts <= lastVideoPtsUs)
                                pts = lastVideoPtsUs + 1;
                            lastVideoPtsUs = pts;

                            var raw = s.VarData.ToByteArray();
                            using var bb = ByteBuffer.Wrap(raw);
                            var info = new MediaCodec.BufferInfo();
                            info.Set(0, raw.Length, pts, isKey ? MediaCodecBufferFlags.KeyFrame : MediaCodecBufferFlags.None);
                            muxer.WriteSampleData(videoTrack, bb, info);
                            writtenSamples++;
                        }
                        else if (s.VarKind == KindAudio && audioTrack >= 0 && !waitingKey)
                        {
                            long pts = Math.Max(0, s.VarPts - basePtsUs);
                            if (pts <= lastAudioPtsUs)
                                pts = lastAudioPtsUs + 1;
                            lastAudioPtsUs = pts;

                            var raw = s.VarData.ToByteArray();
                            using var bb = ByteBuffer.Wrap(raw);
                            var info = new MediaCodec.BufferInfo();
                            info.Set(0, raw.Length, pts, MediaCodecBufferFlags.None);
                            muxer.WriteSampleData(audioTrack, bb, info);
                            writtenSamples++;
                        }
                    }
                }
                catch (Exception ex)
                {
                    ErrorReporter.Report("EventClip", ex, "OnSamples");
                    CleanupLocked(keepFile: false);
                }
            }
        }

        public void Stop()
        {
            lock (sync)
            {
                if (recording)
                    FinishLocked();
            }
        }

        private void StartMuxerLocked()
        {
            SplitAnnexB(videoCsd, out var sps, out var pps);
            if (sps == null || pps == null)
                return;

            var vFmt = MediaFormat.CreateVideoFormat("video/avc", width, height);
            vFmt.SetByteBuffer("csd-0", ByteBuffer.Wrap(sps));
            vFmt.SetByteBuffer("csd-1", ByteBuffer.Wrap(pps));
            videoTrack = muxer.AddTrack(vFmt);

            if (audioCsd != null && audioCsd.Length > 0)
            {
                var aFmt = MediaFormat.CreateAudioFormat("audio/mp4a-latm", 44100, 1);
                aFmt.SetByteBuffer("csd-0", ByteBuffer.Wrap(audioCsd));
                audioTrack = muxer.AddTrack(aFmt);
            }

            muxer.Start();
            muxerStarted = true;
        }

        private void FinishLocked()
        {
            bool saved = muxerStarted && writtenSamples > 5;
            string savedPath = currentPath;
            string camName = currentCamName;
            var type = currentType;
            int level = currentLevel;
            CleanupLocked(keepFile: saved);

            if (saved && !string.IsNullOrEmpty(savedPath) && File.Exists(savedPath))
            {
                string machineId = DependencyService.Get<DependencyHelper.MethodExt>()?.MachineId() ?? "";
                long tsMs = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
                EventHistoryStore.Add(camName, machineId, type, level, savedPath, tsMs);
                _ = System.Threading.Tasks.Task.Run(() =>
                    GoogleDriveClips.UploadLocalClipInBackgroundAsync(savedPath, camName, type, level, tsMs));
            }
        }

        private void CleanupLocked(bool keepFile)
        {
            recording = false;
            try
            {
                if (muxer != null)
                {
                    if (muxerStarted)
                    {
                        try { muxer.Stop(); } catch { }
                    }
                    try { muxer.Release(); } catch { }
                }
            }
            finally
            {
                muxer = null;
                muxerStarted = false;
                videoTrack = -1;
                audioTrack = -1;
                if (!keepFile && !string.IsNullOrEmpty(currentPath) && File.Exists(currentPath))
                {
                    try { File.Delete(currentPath); } catch { }
                }
                currentPath = null;
            }
        }

        private static void PruneOldClipsLocked()
        {
            try
            {
                var files = new DirectoryInfo(ClipsDirectory)
                    .GetFiles("EVT_*.mp4")
                    .OrderByDescending(f => f.LastWriteTimeUtc)
                    .ToList();
                for (int i = MaxStoredClips; i < files.Count; i++)
                {
                    try { files[i].Delete(); } catch { }
                }
            }
            catch
            {
            }
        }

        private static void SplitAnnexB(byte[] csd, out byte[] sps, out byte[] pps)
        {
            sps = null;
            pps = null;
            if (csd == null || csd.Length < 8)
                return;

            var starts = new List<int>();
            for (int i = 0; i < csd.Length - 3; i++)
            {
                if (csd[i] == 0 && csd[i + 1] == 0 &&
                    ((csd[i + 2] == 1) || (i + 3 < csd.Length && csd[i + 2] == 0 && csd[i + 3] == 1)))
                {
                    starts.Add(i);
                    i += 2;
                }
            }

            for (int i = 0; i < starts.Count; i++)
            {
                int start = starts[i];
                int end = (i + 1 < starts.Count) ? starts[i + 1] : csd.Length;
                int headerLen = (csd[start + 2] == 1) ? 3 : 4;
                if (start + headerLen >= end)
                    continue;
                int nalType = csd[start + headerLen] & 0x1F;
                var nal = new byte[end - start];
                System.Buffer.BlockCopy(csd, start, nal, 0, nal.Length);
                if (nalType == 7) sps = nal;
                else if (nalType == 8) pps = nal;
            }
        }
    }
}
