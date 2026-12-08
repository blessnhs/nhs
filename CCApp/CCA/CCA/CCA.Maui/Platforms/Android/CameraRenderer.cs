using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using Android;
using Android.App;
using Android.Content;
using Android.Content.PM;
using Android.Graphics;
using Android.Hardware.Camera2;
using Android.Hardware.Camera2.Params;
using Android.Media;
using Android.OS;
using Android.Views;
using Android.Widget;
using AndroidX.Core.Content;
using CCA;
using CCA.Droid;
using CCA.Navigation;
using CCA.Page;
using DependencyHelper.Droid;
using Color = Android.Graphics.Color;
using Environment = System.Environment;
using Size = Android.Util.Size;

namespace FullCameraApp.Droid
{
    /// <summary>
    /// Android Camera2 기반 카메라 송출 렌더러.
    ///  - 구형 Android.Hardware.Camera(API 1)를 제거하고 Camera2 + 백그라운드 HandlerThread + ImageReader(YUV_420_888)로 동작
    ///  - 시청자가 없을 때는 YUV→NV21 변환을 생략해 CPU/발열 절감
    ///  - 무료(SD 640×480 / 30분 제한) / 프리미엄(HD 1280×720 / 무제한) 및 양방향 음성(TalkAudioPlayer) 지원
    /// </summary>
    public class CameraPageRenderer : FrameLayout, TextureView.ISurfaceTextureListener
    {
        public int quality = 65;

        // H.264 + AAC 송신기 (서버 경유 시청자용)
        public AvStreamSender avSender = new AvStreamSender();
        // 시청자 → 카메라 양방향 음성(말하기) 수신/재생기
        private readonly TalkAudioPlayer talkPlayer = new TalkAudioPlayer();
        // 움직임·소리 감지 엔진 (프리미엄 전용)
        private readonly MotionSoundDetector detector = new MotionSoundDetector();

        // 시청자 없음 자동 닫기
        public const int NoViewerCloseSeconds = 10;
        public DateTime startTime = DateTime.Now;
        public long startTickMs = Environment.TickCount64;
        public DateTime lastViewerTime = DateTime.Now;
        private int closeRequested = 0;

        public volatile bool isDestroy = false;

        private readonly CameraPage page;
        private readonly object cameraLock = new();

        private TextureView liveView;
        private SurfaceTexture surfaceTexture;
        private Surface previewSurface;

        private CameraManager cameraManager;
        private CameraDevice cameraDevice;
        private CameraCaptureSession captureSession;
        private CaptureRequest.Builder previewRequestBuilder;
        private ImageReader imageReader;

        private HandlerThread backgroundThread;
        private Handler backgroundHandler;

        private LensFacing currentFacing = LensFacing.Front;
        private string currentCameraId;
        private int sensorOrientation = 90;
        private int previewWidth = 640;
        private int previewHeight = 480;
        private bool flashAvailable;
        private bool flashEnabled;
        private int aeCompMin;
        private int aeCompMax;
        private bool nightModeEnabled;
        private bool lowBatteryAlertSent;
        private Android.Util.Range targetFpsRange;
        private bool continuousVideoAfSupported;

        private long lastBatteryCheckMs;
        private long lastStatusCheckMs;
        private long lastIdleCheckMs;

        // 재사용 버퍼 (프레임마다 GC 할당 방지)
        private byte[] nv21Buffer;
        private byte[] yScratch;
        private byte[] uScratch;
        private byte[] vScratch;

        private Activity Activity => Context as Activity ?? Platform.CurrentActivity;

        public CameraPageRenderer(Context context, CameraPage owner) : base(context)
        {
            page = owner;
            page.OnControl += Element_OnControl;

            startTime = DateTime.Now;
            startTickMs = Environment.TickCount64;
            lastViewerTime = DateTime.Now;

            cameraManager = (CameraManager)context.GetSystemService(Context.CameraService);

            detector.OnDetected = (alertType, level) =>
            {
                string camName = DeviceInfo.Model ?? "카메라";
                NetProcess.SendCameraAlert(alertType, level);
                avSender.TriggerEventClip(alertType, level, camName);
                string mid = DependencyService.Get<DependencyHelper.MethodExt>()?.MachineId() ?? "";
                EventHistoryStore.Add(camName, mid, alertType, level);
            };
            avSender.OnAudioPcm = (pcm, len) => detector.FeedPcm(pcm, len);

            // 상시 감시 모드 진입 시(또는 이전 설정이 ON이면) 프리미엄 계정은 자동으로 감지 ON 시작
            if (User.IsPremium && User.GetCameraGuardEnabled(defaultValue: owner.StandbyMode))
            {
                detector.SetEnabled(true);
            }

            DirectServer.KeyFrameNeeded = () => avSender.RequestKeyFrame();
            DirectServer.Start();
            UdpLink.KeyFrameNeeded = () => avSender.RequestKeyFrame();

            SetupUserInterface();
            liveView.SurfaceTextureListener = this;
        }

        private void SetupUserInterface()
        {
            SetBackgroundColor(Color.Black);
            KeepScreenOn = true;
            liveView = new TextureView(Context);
            AddView(liveView, new FrameLayout.LayoutParams(LayoutParams.MatchParent, LayoutParams.MatchParent));
        }

        public void DisconnectPage()
        {
            page.OnControl -= Element_OnControl;
            ReleaseCamera();
        }

        public void CloseByMaxDuration()
        {
            page?.TriggerMaxDurationClose();
        }

        public void CloseByNoViewer()
        {
            if (Interlocked.Exchange(ref closeRequested, 1) == 1)
                return;

            _ = CloseCameraPopupAsync();
        }

        private async Task CloseCameraPopupAsync()
        {
            try
            {
                if (page != null)
                    await PopupNavigation.Instance.RemovePageAsync(page, () =>
                    {
                        lock (NetProcess.TargetPlayerId)
                            return !isDestroy && !page.StandbyMode && !detector.Enabled && NetProcess.TargetPlayerId.Count == 0;
                    });
            }
            finally
            {
                lastViewerTime = DateTime.Now;
                Interlocked.Exchange(ref closeRequested, 0);
            }
        }

        private void Element_OnControl(string parameter, Action<string> action)
        {
            switch (parameter)
            {
                case "switch_camera":
                    SwitchCamera();
                    break;
                case "Flash":
                    ToggleFlash();
                    break;
                case "quality_up":
                    QualityUp();
                    break;
                case "quality_down":
                    QualityDown();
                    break;
                case "MIC":
                    avSender.SetAudioEnabled(!avSender.AudioEnabled);
                    break;
                case "ALERT":
                    if (User.IsPremium)
                    {
                        bool next = !detector.Enabled;
                        detector.SetEnabled(next);
                        User.SetCameraGuardEnabled(next);
                    }
                    break;
                case "NIGHT":
                    ToggleNightMode();
                    break;
            }
        }

        public void QualityUp()
        {
            quality = Math.Min(100, quality + 10);
            ApplyQuality();
        }

        public void QualityDown()
        {
            quality = Math.Max(10, quality - 10);
            ApplyQuality();
        }

        private void ApplyQuality()
        {
            int w = avSender.Width > 0 ? avSender.Width : AvStreamSender.CurrentMaxWidth;
            int h = avSender.Height > 0 ? avSender.Height : AvStreamSender.CurrentMaxHeight;
            int baseBps = AvStreamSender.DefaultBitrate(w, h);
            avSender.SetBitrate(baseBps * Math.Max(10, quality) / 65);
        }

        public void ToggleFlash()
        {
            lock (cameraLock)
            {
                if (isDestroy || !flashAvailable || captureSession == null || previewRequestBuilder == null)
                    return;

                try
                {
                    flashEnabled = !flashEnabled;
                    previewRequestBuilder.Set(CaptureRequest.FlashMode, (int)(flashEnabled ? FlashMode.Torch : FlashMode.Off));
                    captureSession.SetRepeatingRequest(previewRequestBuilder.Build(), null, backgroundHandler);
                }
                catch (Exception ex)
                {
                    Method_Android.NotificationException(ex);
                }
            }
        }

        public void ToggleNightMode()
        {
            lock (cameraLock)
            {
                if (isDestroy || captureSession == null || previewRequestBuilder == null)
                    return;

                nightModeEnabled = !nightModeEnabled;
                try
                {
                    int comp = nightModeEnabled && aeCompMax > 0
                        ? Math.Max(1, (int)Math.Round(aeCompMax * 0.75))
                        : 0;
                    comp = Math.Clamp(comp, aeCompMin, aeCompMax);
                    previewRequestBuilder.Set(CaptureRequest.ControlAeExposureCompensation, comp);
                    captureSession.SetRepeatingRequest(previewRequestBuilder.Build(), null, backgroundHandler);
                }
                catch (Exception ex)
                {
                    Method_Android.NotificationException(ex);
                }
            }
        }

        public void SwitchCamera()
        {
            if (isDestroy || surfaceTexture == null)
                return;

            currentFacing = currentFacing == LensFacing.Front ? LensFacing.Back : LensFacing.Front;
            flashEnabled = false;
            nightModeEnabled = false;
            CloseCameraHardwareOnly();
            OpenCamera2();
        }

        internal void UpdateStreamStatus(int viewers, int width, int height)
        {
            MainThread.BeginInvokeOnMainThread(() =>
            {
                if (!isDestroy)
                    page.UpdateStreamStatus(viewers, DirectServer.PeerCount, UdpLink.P2pSendingCount, UdpLink.RelaySendingCount, width, height,
                        avSender.Bitrate, avSender.AudioEnabled, detector.Enabled, nightModeEnabled, avSender.IsRecordingEventClip, quality, MainActivity.BatteryLevel);
            });
        }

        // =====================================================================
        // Camera2 수명주기
        // =====================================================================
        private void StartBackgroundThread()
        {
            if (backgroundThread != null)
                return;

            backgroundThread = new HandlerThread("cam2-bg");
            backgroundThread.Start();
            backgroundHandler = new Handler(backgroundThread.Looper);
        }

        private void StopBackgroundThread()
        {
            var thread = backgroundThread;
            backgroundThread = null;
            backgroundHandler = null;
            if (thread == null)
                return;

            try
            {
                thread.QuitSafely();
                thread.Join(500);
            }
            catch
            {
            }
        }

        private string SelectCameraId(LensFacing desiredFacing)
        {
            string[] ids = cameraManager?.GetCameraIdList();
            if (ids == null || ids.Length == 0)
                return null;

            foreach (var id in ids)
            {
                var chars = cameraManager.GetCameraCharacteristics(id);
                var facingObj = chars.Get(CameraCharacteristics.LensFacing) as Java.Lang.Integer;
                if (facingObj != null && facingObj.IntValue() == (int)desiredFacing)
                    return id;
            }

            return ids[0];
        }

        private static Size ChoosePreviewSize(StreamConfigurationMap map)
        {
            int maxPixels = AvStreamSender.CurrentMaxWidth * AvStreamSender.CurrentMaxHeight;
            var yuvSizes = map?.GetOutputSizes((int)ImageFormatType.Yuv420888);
            var surfaceSizes = map?.GetOutputSizes(Java.Lang.Class.FromType(typeof(SurfaceTexture)));

            IEnumerable<Size> candidates = yuvSizes ?? surfaceSizes;
            if (yuvSizes != null && surfaceSizes != null)
            {
                var surfaceSet = new HashSet<(int, int)>(surfaceSizes.Select(s => (s.Width, s.Height)));
                var common = yuvSizes.Where(s => surfaceSet.Contains((s.Width, s.Height))).ToArray();
                if (common.Length > 0)
                    candidates = common;
            }

            if (candidates == null)
                return new Size(640, 480);

            var list = candidates.ToArray();
            if (list.Length == 0)
                return new Size(640, 480);

            var fit = list.Where(s => s.Width * s.Height <= maxPixels)
                          .OrderByDescending(s => (s.Width % 16 == 0 && s.Height % 16 == 0) ? 1 : 0)
                          .ThenByDescending(s => s.Width * s.Height)
                          .FirstOrDefault();

            return fit ?? list.OrderBy(s => s.Width * s.Height).First();
        }

        private static Android.Util.Range ChooseFpsRange(CameraCharacteristics chars)
        {
            try
            {
                var raw = chars.Get(CameraCharacteristics.ControlAeAvailableTargetFpsRanges);
                if (raw == null)
                    return null;

                var ranges = raw.ToArray<Android.Util.Range>();
                if (ranges == null || ranges.Length == 0)
                    return null;

                int want = AvStreamSender.Fps;
                Android.Util.Range best = null;
                int bestLower = -1;
                int bestUpper = int.MaxValue;

                foreach (var r in ranges)
                {
                    if (r == null)
                        continue;
                    int lower = ((Java.Lang.Integer)r.Lower).IntValue();
                    int upper = ((Java.Lang.Integer)r.Upper).IntValue();
                    if (upper < want)
                        continue;

                    if (best == null || lower > bestLower || (lower == bestLower && upper < bestUpper))
                    {
                        best = r;
                        bestLower = lower;
                        bestUpper = upper;
                    }
                }
                return best;
            }
            catch
            {
                return null;
            }
        }

        private void OpenCamera2()
        {
            try
            {
                if (isDestroy || cameraManager == null || surfaceTexture == null)
                    return;

                if (ContextCompat.CheckSelfPermission(Context, Manifest.Permission.Camera) != Permission.Granted)
                {
                    MainThread.BeginInvokeOnMainThread(() => page.ShowCameraError());
                    return;
                }

                StartBackgroundThread();

                string camId = SelectCameraId(currentFacing);
                if (string.IsNullOrEmpty(camId))
                {
                    MainThread.BeginInvokeOnMainThread(() => page.ShowCameraError());
                    return;
                }

                currentCameraId = camId;
                var chars = cameraManager.GetCameraCharacteristics(camId);
                var facingObj = chars.Get(CameraCharacteristics.LensFacing) as Java.Lang.Integer;
                if (facingObj != null)
                    currentFacing = (LensFacing)facingObj.IntValue();

                var orientObj = chars.Get(CameraCharacteristics.SensorOrientation) as Java.Lang.Integer;
                sensorOrientation = orientObj?.IntValue() ?? 90;

                var flashObj = chars.Get(CameraCharacteristics.FlashInfoAvailable) as Java.Lang.Boolean;
                flashAvailable = flashObj?.BooleanValue() ?? false;
                flashEnabled = false;

                aeCompMin = 0;
                aeCompMax = 0;
                if (chars.Get(CameraCharacteristics.ControlAeCompensationRange) is Android.Util.Range aeRange)
                {
                    aeCompMin = (aeRange.Lower as Java.Lang.Integer)?.IntValue() ?? 0;
                    aeCompMax = (aeRange.Upper as Java.Lang.Integer)?.IntValue() ?? 0;
                }

                continuousVideoAfSupported = false;
                var afModes = chars.Get(CameraCharacteristics.ControlAfAvailableModes)?.ToArray<int>();
                if (afModes != null && afModes.Contains((int)ControlAFMode.ContinuousVideo))
                    continuousVideoAfSupported = true;

                targetFpsRange = ChooseFpsRange(chars);

                var map = chars.Get(CameraCharacteristics.ScalerStreamConfigurationMap) as StreamConfigurationMap;
                var chosen = ChoosePreviewSize(map);
                previewWidth = chosen.Width;
                previewHeight = chosen.Height;

                imageReader = ImageReader.NewInstance(previewWidth, previewHeight, ImageFormatType.Yuv420888, 2);
                imageReader.SetOnImageAvailableListener(new ImageAvailableListener(this), backgroundHandler);

                MainThread.BeginInvokeOnMainThread(UpdatePreviewTransform);

                cameraManager.OpenCamera(camId, new DeviceStateCallback(this), backgroundHandler);
            }
            catch (Exception ex)
            {
                MainThread.BeginInvokeOnMainThread(() => page.ShowCameraError());
                Method_Android.NotificationException(ex);
            }
        }

        private void OnCameraOpened(CameraDevice device)
        {
            lock (cameraLock)
            {
                if (isDestroy || surfaceTexture == null || imageReader == null)
                {
                    try { device.Close(); } catch { }
                    return;
                }

                cameraDevice = device;
                try
                {
                    surfaceTexture.SetDefaultBufferSize(previewWidth, previewHeight);
                    previewSurface = new Surface(surfaceTexture);

                    previewRequestBuilder = cameraDevice.CreateCaptureRequest(CameraTemplate.Preview);
                    previewRequestBuilder.AddTarget(previewSurface);
                    previewRequestBuilder.AddTarget(imageReader.Surface);
                    previewRequestBuilder.Set(CaptureRequest.ControlMode, (int)ControlMode.Auto);
                    previewRequestBuilder.Set(CaptureRequest.ControlAeMode, (int)ControlAEMode.On);
                    if (continuousVideoAfSupported)
                        previewRequestBuilder.Set(CaptureRequest.ControlAfMode, (int)ControlAFMode.ContinuousVideo);
                    if (targetFpsRange != null)
                        previewRequestBuilder.Set(CaptureRequest.ControlAeTargetFpsRange, targetFpsRange);

                    var outputs = new List<Surface> { previewSurface, imageReader.Surface };
#pragma warning disable CA1422
                    cameraDevice.CreateCaptureSession(outputs, new SessionStateCallback(this), backgroundHandler);
#pragma warning restore CA1422
                }
                catch (Exception ex)
                {
                    MainThread.BeginInvokeOnMainThread(() => page.ShowCameraError());
                    Method_Android.NotificationException(ex);
                }
            }
        }

        private void OnSessionConfigured(CameraCaptureSession session)
        {
            lock (cameraLock)
            {
                if (isDestroy || cameraDevice == null || previewRequestBuilder == null)
                {
                    try { session.Close(); } catch { }
                    return;
                }

                captureSession = session;
                try
                {
                    captureSession.SetRepeatingRequest(previewRequestBuilder.Build(), null, backgroundHandler);
                    avSender.Start(previewWidth, previewHeight, sensorOrientation);
                    ApplyQuality();
                    avSender.RequestKeyFrame();
                    MainThread.BeginInvokeOnMainThread(UpdatePreviewTransform);
                }
                catch (Exception ex)
                {
                    MainThread.BeginInvokeOnMainThread(() => page.ShowCameraError());
                    Method_Android.NotificationException(ex);
                }
            }
        }

        private void OnCameraError()
        {
            CloseCameraHardwareOnly();
            if (!isDestroy)
                MainThread.BeginInvokeOnMainThread(() => page.ShowCameraError());
        }

        // =====================================================================
        // Camera2 프레임 수신 (백그라운드 HandlerThread)
        // =====================================================================
        private void OnImageAvailable(ImageReader reader)
        {
            Android.Media.Image image = null;
            try
            {
                image = reader.AcquireLatestImage();
                if (image == null || isDestroy)
                    return;

                long nowMs = Environment.TickCount64;

                // 무료 플랜 최대 송출 시간(30분) 초과 시 종료 (상시 대기 모드 및 프리미엄은 유지)
                long maxDurationMs = CameraPage.CurrentMaxStreamDurationMs;
                if (!page.StandbyMode && maxDurationMs > 0 && nowMs - startTickMs >= maxDurationMs)
                {
                    CloseByMaxDuration();
                    return;
                }

                int viewers;
                lock (NetProcess.TargetPlayerId)
                    viewers = NetProcess.TargetPlayerId.Count;
                bool hasViewers = viewers > 0;
                bool needEncode = hasViewers || avSender.IsRecordingEventClip;
                avSender.SetHasViewers(needEncode);
                detector.SetHasViewers(hasViewers);

                if (hasViewers || page.StandbyMode || detector.Enabled || avSender.IsRecordingEventClip)
                {
                    lastViewerTime = DateTime.Now;
                }
                else if (nowMs - lastIdleCheckMs >= 200)
                {
                    lastIdleCheckMs = nowMs;
                    if ((DateTime.Now - lastViewerTime).TotalSeconds >= NoViewerCloseSeconds)
                    {
                        CloseByNoViewer();
                        return;
                    }
                }

                if (nowMs - lastBatteryCheckMs >= 5000)
                {
                    lastBatteryCheckMs = nowMs;
                    int battery = MainActivity.BatteryLevel;
                    NetProcess.SendMachineStatus(battery);
                    if (battery >= 0 && battery <= 15 && !lowBatteryAlertSent)
                    {
                        lowBatteryAlertSent = true;
                        NetProcess.SendCameraAlert(AlertEventType.AlertBatteryLow, battery);
                        string mid = DependencyService.Get<DependencyHelper.MethodExt>()?.MachineId() ?? "";
                        EventHistoryStore.Add(DeviceInfo.Model ?? "카메라", mid, AlertEventType.AlertBatteryLow, battery);
                    }
                    else if (battery >= 25)
                    {
                        lowBatteryAlertSent = false;
                    }
                }

                if (nowMs - lastStatusCheckMs >= 1000)
                {
                    lastStatusCheckMs = nowMs;
                    UpdateStreamStatus(viewers, image.Width, image.Height);
                }

                if (detector.Enabled)
                {
                    FeedMotionFromImage(image);
                }

                // 시청자도 없고 이벤트 클립 녹화 중도 아니면 YUV→NV21 변환 자체를 생략해 CPU/발열 절감
                if (!needEncode)
                    return;

                if (ConvertYuv420888ToNv21(image))
                    avSender.PushNv21(nv21Buffer);
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
            finally
            {
                try { image?.Close(); } catch { }
            }
        }

        private long lastMotionFeedMs;
        private void FeedMotionFromImage(Android.Media.Image image)
        {
            long now = Environment.TickCount64;
            if (now - lastMotionFeedMs < 500)
                return;
            lastMotionFeedMs = now;

            var planes = image.GetPlanes();
            if (planes == null || planes.Length < 1)
                return;

            var yPlane = planes[0];
            var yBuf = yPlane.Buffer;
            int yRemaining = yBuf.Remaining();
            if (yRemaining <= 0)
                return;

            yBuf.Rewind();
            if (yScratch == null || yScratch.Length < yRemaining)
                yScratch = new byte[yRemaining];
            yBuf.Get(yScratch, 0, yRemaining);
            detector.FeedLuma(yScratch, yRemaining, image.Width, image.Height, yPlane.RowStride, yPlane.PixelStride);
        }

        private bool ConvertYuv420888ToNv21(Android.Media.Image image)
        {
            var planes = image.GetPlanes();
            if (planes == null || planes.Length < 3)
                return false;

            int width = image.Width;
            int height = image.Height;
            int ySize = width * height;
            int totalSize = ySize + ySize / 2;

            if (nv21Buffer == null || nv21Buffer.Length != totalSize)
                nv21Buffer = new byte[totalSize];

            // 1. Y 평면 복사
            var yPlane = planes[0];
            var yBuf = yPlane.Buffer;
            int yRowStride = yPlane.RowStride;
            int yPixelStride = yPlane.PixelStride;
            int yRemaining = yBuf.Remaining();
            yBuf.Rewind();

            if (yRowStride == width && yPixelStride == 1 && yRemaining >= ySize)
            {
                yBuf.Get(nv21Buffer, 0, ySize);
            }
            else
            {
                if (yScratch == null || yScratch.Length < yRemaining)
                    yScratch = new byte[yRemaining];
                yBuf.Get(yScratch, 0, yRemaining);

                int dstPos = 0;
                for (int row = 0; row < height; row++)
                {
                    int rowStart = row * yRowStride;
                    if (yPixelStride == 1)
                    {
                        int len = Math.Min(width, yRemaining - rowStart);
                        if (len > 0)
                            Buffer.BlockCopy(yScratch, rowStart, nv21Buffer, dstPos, len);
                    }
                    else
                    {
                        for (int col = 0; col < width; col++)
                        {
                            int srcIdx = rowStart + col * yPixelStride;
                            nv21Buffer[dstPos + col] = srcIdx < yRemaining ? yScratch[srcIdx] : (byte)0;
                        }
                    }
                    dstPos += width;
                }
            }

            // 2. U(planes[1]) + V(planes[2]) → NV21(VU 인터리브)
            var uPlane = planes[1];
            var vPlane = planes[2];
            var uBuf = uPlane.Buffer;
            var vBuf = vPlane.Buffer;
            int uRemaining = uBuf.Remaining();
            int vRemaining = vBuf.Remaining();
            uBuf.Rewind();
            vBuf.Rewind();

            if (uScratch == null || uScratch.Length < uRemaining)
                uScratch = new byte[uRemaining];
            if (vScratch == null || vScratch.Length < vRemaining)
                vScratch = new byte[vRemaining];

            uBuf.Get(uScratch, 0, uRemaining);
            vBuf.Get(vScratch, 0, vRemaining);

            int uvWidth = width / 2;
            int uvHeight = height / 2;
            int uRowStride = uPlane.RowStride;
            int vRowStride = vPlane.RowStride;
            int uPixelStride = uPlane.PixelStride;
            int vPixelStride = vPlane.PixelStride;

            int outIdx = ySize;
            for (int row = 0; row < uvHeight; row++)
            {
                int vRowStart = row * vRowStride;
                int uRowStart = row * uRowStride;
                for (int col = 0; col < uvWidth; col++)
                {
                    int vIdx = vRowStart + col * vPixelStride;
                    int uIdx = uRowStart + col * uPixelStride;
                    nv21Buffer[outIdx++] = vIdx < vRemaining ? vScratch[vIdx] : (byte)128;
                    nv21Buffer[outIdx++] = uIdx < uRemaining ? uScratch[uIdx] : (byte)128;
                }
            }

            return true;
        }

        // =====================================================================
        // 리소스 정리
        // =====================================================================
        private void CloseCameraHardwareOnly()
        {
            avSender.Stop();

            lock (cameraLock)
            {
                try { captureSession?.StopRepeating(); } catch { }
                try { captureSession?.Close(); } catch { }
                captureSession = null;

                try { cameraDevice?.Close(); } catch { }
                cameraDevice = null;

                try { imageReader?.Close(); } catch { }
                imageReader = null;

                try { previewSurface?.Release(); } catch { }
                previewSurface = null;

                previewRequestBuilder = null;
            }
        }

        private void ReleaseCamera()
        {
            if (isDestroy)
                return;

            isDestroy = true;
            avSender.OnAudioPcm = null;
            detector.Stop();
            talkPlayer.Stop();
            DirectServer.KeyFrameNeeded = null;
            DirectServer.Stop();
            UdpLink.KeyFrameNeeded = null;
            UdpLink.DropAllSenders();
            CloseCameraHardwareOnly();
            StopBackgroundThread();
        }

        // =====================================================================
        // TextureView.ISurfaceTextureListener
        // =====================================================================
        public void OnSurfaceTextureAvailable(SurfaceTexture surface, int width, int height)
        {
            isDestroy = false;
            surfaceTexture = surface;
            DirectServer.KeyFrameNeeded = () => avSender.RequestKeyFrame();
            DirectServer.Start();
            UdpLink.KeyFrameNeeded = () => avSender.RequestKeyFrame();
            talkPlayer.Start(muted => avSender.SetTalkbackMuted(muted));
            OpenCamera2();
        }

        public bool OnSurfaceTextureDestroyed(SurfaceTexture surface)
        {
            surfaceTexture = null;
            ReleaseCamera();
            return true;
        }

        public void OnSurfaceTextureSizeChanged(SurfaceTexture surface, int width, int height)
        {
            UpdatePreviewTransform();
        }

        public void OnSurfaceTextureUpdated(SurfaceTexture surface)
        {
        }

        private void UpdatePreviewTransform()
        {
            if (liveView == null || liveView.Width <= 0 || liveView.Height <= 0 || previewWidth <= 0 || previewHeight <= 0)
                return;

            try
            {
                int viewWidth = liveView.Width;
                int viewHeight = liveView.Height;
                float cx = viewWidth / 2f;
                float cy = viewHeight / 2f;

                var rotation = Activity?.WindowManager?.DefaultDisplay?.Rotation ?? SurfaceOrientation.Rotation0;
                bool isLandscapeDisplay = rotation is SurfaceOrientation.Rotation90 or SurfaceOrientation.Rotation270;

                // Camera2 + TextureView: 세로(Rotation0)에서 센서 90/270° 카메라는 이미 세로로 회전되어 그려짐
                float contentW = (!isLandscapeDisplay && sensorOrientation % 180 != 0) ? previewHeight : previewWidth;
                float contentH = (!isLandscapeDisplay && sensorOrientation % 180 != 0) ? previewWidth : previewHeight;

                float scale = Math.Min(viewWidth / contentW, viewHeight / contentH);
                float sx = (contentW * scale) / viewWidth;
                float sy = (contentH * scale) / viewHeight;

                using var matrix = new Matrix();
                if (isLandscapeDisplay)
                {
                    matrix.SetScale(sy, sx, cx, cy);
                    matrix.PostRotate(rotation == SurfaceOrientation.Rotation90 ? 270f : 90f, cx, cy);
                }
                else
                {
                    matrix.SetScale(sx, sy, cx, cy);
                    if (rotation == SurfaceOrientation.Rotation180)
                        matrix.PostRotate(180f, cx, cy);
                }

                liveView.SetTransform(matrix);
            }
            catch
            {
            }
        }

        // =====================================================================
        // Camera2 콜백 래퍼
        // =====================================================================
        private sealed class DeviceStateCallback(CameraPageRenderer owner) : CameraDevice.StateCallback
        {
            public override void OnOpened(CameraDevice camera) => owner.OnCameraOpened(camera);

            public override void OnDisconnected(CameraDevice camera)
            {
                try { camera.Close(); } catch { }
                owner.OnCameraError();
            }

            public override void OnError(CameraDevice camera, CameraError error)
            {
                ErrorReporter.Report("Camera2", $"CameraDevice.OnError: {error}");
                try { camera.Close(); } catch { }
                owner.OnCameraError();
            }
        }

        private sealed class SessionStateCallback(CameraPageRenderer owner) : CameraCaptureSession.StateCallback
        {
            public override void OnConfigured(CameraCaptureSession session) => owner.OnSessionConfigured(session);

            public override void OnConfigureFailed(CameraCaptureSession session)
            {
                ErrorReporter.Report("Camera2", "CameraCaptureSession.OnConfigureFailed");
                owner.OnCameraError();
            }
        }

        private sealed class ImageAvailableListener(CameraPageRenderer owner)
            : Java.Lang.Object, ImageReader.IOnImageAvailableListener
        {
            public void OnImageAvailable(ImageReader reader) => owner.OnImageAvailable(reader);
        }
    }
}
