using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Threading;
using System.Threading.Tasks;
using Android.App;
using Android.Content;
using Android.Graphics;
using Android.Views;
using Android.Widget;
using FullCameraApp.Droid;
using Xamarin.Forms.Platform.Android;
using Rg.Plugins.Popup.Services;
using Xamarin.Essentials;
using CCA.Page;
using CCA;
using rtaNetworking.Streaming;
using CCA.Droid;
using DependencyHelper;
using DependencyHelper.Droid;
using Android.Content.PM;
using System.Linq;

[assembly: Xamarin.Forms.ExportRenderer(typeof(CameraPage), typeof(CameraPageRenderer))]
namespace FullCameraApp.Droid
{

    public class mPreviewCallback : Java.Lang.Object, Android.Hardware.Camera.IPreviewCallback
    {

        public mPreviewCallback(CameraPageRenderer _renderer)
        {
            renderer = _renderer;
        }

        public long total_bytes_sent = 0;

        public CameraPageRenderer renderer;


        DateTime checktime = DateTime.Now;
        DateTime checktimeBattery = DateTime.Now;
        DateTime checktimeStatus = DateTime.Now;
        //그냥 놔두면 0~100ms 단위로 호출이 되기 때문에 부하가 심하다

        public void OnPreviewFrame(byte[] data, Android.Hardware.Camera camera)
        {
            bool requeue = false;
            try
            {
 
                if (data == null)
                    return;

                if (camera == null)
                    return;

                if (renderer == null)
                    return;

                if (renderer.isDestroy == true)
                    return;

                // 다음 버퍼 예약은 이 프레임을 다 쓴 뒤(finally)에 한다 (복사 중 덮어쓰기 방지)
                requeue = true;

                var prm = camera.GetParameters();     // 프레임마다 여러 번 부르면 UI 스레드가 느려져서 한 번만
                if (prm == null)
                    return;
                var imageformat = prm.PreviewFormat;


                if (checktime > DateTime.Now)
                {
                    return;
                }

                // (예전: 1시간이 지나면 창을 닫았음 → 제거)


                checktime = checktime.AddMilliseconds(20);

                if (checktimeBattery < DateTime.Now)
                {
                    checktimeBattery = checktimeBattery.AddMilliseconds(1000 * 5);
                    NetProcess.SendMachineStatus(MainActivity.BatteryLevel);
                }

                // (예전: 시청자가 모두 나가면 창을 닫았음 → 제거. 카메라 화면은 계속 유지)
                // 시청자가 없는 동안은 인코딩/마이크 녹음을 쉬고, 다시 들어오면 자동으로 재개
                bool hasViewers = NetProcess.TargetPlayerId.Count > 0;
                renderer.avSender.SetHasViewers(hasViewers);

                int width = prm.PreviewSize.Width;
                int height = prm.PreviewSize.Height;

                // 서버 경유 시청자: H.264 + AAC (AvStreamSender 가 fps 제한/인코딩/전송을 백그라운드에서 처리)
                if (imageformat == ImageFormatType.Nv21 && NetProcess.TargetPlayerId.Count > 0)
                {
                    renderer.avSender.PushNv21(data);
                }

                if (checktimeStatus < DateTime.Now)
                {
                    checktimeStatus = DateTime.Now.AddSeconds(1);
                    renderer.textViewMain.Text = width + "x" + height + " " + (renderer.avSender.Bitrate / 1000) + "k"
                        + (renderer.avSender.AudioEnabled ? " MIC" : "") + " -" + MainActivity.server._Clients.Count;
                }

                // 같은 와이파이의 MJPEG(HTTP 1801) 접속자가 있을 때만 JPEG 인코딩
                if (MainActivity.server._Clients.Count > 0 &&
                    (imageformat == ImageFormatType.Nv21 || imageformat == ImageFormatType.Yuy2))
                {
                    using (YuvImage img = new YuvImage(data, imageformat, width, height, null))
                    using (System.IO.MemoryStream outStream = new System.IO.MemoryStream())
                    {
                        if (img.CompressToJpeg(new Rect(0, 0, width, height), renderer.quality, outStream) == false)
                            return;

                        total_bytes_sent += outStream.Length;

                        if (MainActivity.server.ImagesSource.Count > 100)
                            MainActivity.server.ImagesSource.Clear();
                        MainActivity.server.ImagesSource.Enqueue(new System.IO.MemoryStream(outStream.ToArray()));
                    }
                }

            }
            catch (System.Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
            finally
            {
                if (requeue && renderer != null && renderer.isDestroy == false && renderer.camera_buffer != null)
                {
                    try { camera.AddCallbackBuffer(renderer.camera_buffer); } catch { }
                }
            }
        }
    }



    public class CameraPageRenderer : PageRenderer, TextureView.ISurfaceTextureListener
    {

        public int quality = 65;
        public int target_pos = 0;

        // H.264 + AAC 송신기 (서버 경유 시청자용)
        public AvStreamSender avSender = new AvStreamSender();
        int currentCameraId = 0;

        // 1280x720 이하 중 가장 큰 프리뷰 (16 의 배수 우선). 예전엔 가장 작은 크기(176x144 등)를 써서 화질이 나빴다
        static Android.Hardware.Camera.Size ChoosePreviewSize(Android.Hardware.Camera.Parameters parameters)
        {
            var sizes = parameters.SupportedPreviewSizes;
            var fit = sizes.Where(s => s.Width * s.Height <= 1280 * 720)
                           .OrderByDescending(s => (s.Width % 16 == 0 && s.Height % 16 == 0) ? 1 : 0)
                           .ThenByDescending(s => s.Width * s.Height)
                           .FirstOrDefault();
            return fit ?? sizes.OrderBy(s => s.Width * s.Height).First();
        }

        void StartSender()
        {
            try
            {
                if (camera == null)
                    return;
                var size = camera.GetParameters().PreviewSize;
                var info = new Android.Hardware.Camera.CameraInfo();
                Android.Hardware.Camera.GetCameraInfo(currentCameraId, info);
                avSender.Start(size.Width, size.Height, info.Orientation);
                avSender.RequestKeyFrame();
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        void ApplyQuality()
        {
            // quality 65 = 기본 비트레이트. 10 단위 Up/Down 으로 비트레이트 조절
            int baseBps = AvStreamSender.DefaultBitrate(avSender.Width > 0 ? avSender.Width : 1280, avSender.Height > 0 ? avSender.Height : 720);
            avSender.SetBitrate(baseBps * Math.Max(10, quality) / 65);
        }

        public ConcurrentQueue<System.IO.MemoryStream> Frames = new ConcurrentQueue<System.IO.MemoryStream>();

        public DateTime startTime = new DateTime();


        public CameraPageRenderer(Context context) : base(context)
        {
            _context = SynchronizationContext.Current;

            NetProcess.JpegStream.Clear();
            NetProcess.AudioStream.Clear();

            MainActivity.server.ImagesSource.Clear();

            startTime = DateTime.Now;
        }

        RelativeLayout mainLayout;

        //내 정보 이미지 카메라
        TextureView liveView;

        // 상대방정보들
        Dictionary<int, ImageView> imageViewDic = new Dictionary<int, ImageView>();

        //퇴장버튼
        public Button exitButton;

        //카메라 스위치
        Button switchButton;

        //가운대 화면 감추기 버튼
        Button mainScreenButton;


        //퀄리티 업 다운
        Button qualityUp;
        Button qualityDown;

        public TextView textViewMain;


        Android.Hardware.Camera camera;

        AudioManagerM audiomgr = new AudioManagerM();

        Activity Activity => this.Context as Activity;

        CameraPage page;

        public bool isDestroy = false;
        bool isFlashOn = true;

        protected override void OnElementChanged(ElementChangedEventArgs<Xamarin.Forms.Page> e)
        {
            base.OnElementChanged(e);

            page = (CameraPage)e.NewElement;


            page.OnControl += Element_OnControl;


            SetupUserInterface();
            SetupEventHandlers();

            Frames.Clear();
        }

        int half_width;
        int half_height;

    

        void AddImageView(int pos)
        {
            ///////////////////////////////////////////////////////////////////////////////
            var imageView = new ImageView(Context);
            imageView.Click += async (s, e) =>
            {
                target_pos = pos;
            };

            RelativeLayout.LayoutParams imageViewParams = new RelativeLayout.LayoutParams(
             RelativeLayout.LayoutParams.WrapContent,
             RelativeLayout.LayoutParams.WrapContent);
            imageViewParams.Height = half_height;
            imageViewParams.Width = half_width;

            imageView.Rotation = 0;
            imageView.LayoutParameters = imageViewParams;
            imageView.SetScaleType(ImageView.ScaleType.FitXy);
            mainLayout.AddView(imageView);
            imageViewDic.Add(pos, imageView);
            ///////////////////////////////////////////////////////////////////////////////
        }


        public void Torch(bool on)
        {
            try
            {
                if (!this.Context.PackageManager.HasSystemFeature(PackageManager.FeatureCameraFlash))
                {
                    Android.Util.Log.Info("ZXING", "Flash not supported on this device");
                    return;
                }

                if (camera == null)
                {
                    Android.Util.Log.Info("ZXING", "NULL Camera");
                    return;
                }

                var p = camera.GetParameters();
                var supportedFlashModes = p.SupportedFlashModes;

                if (supportedFlashModes == null)
                    supportedFlashModes = new List<string>();

                var flashMode = string.Empty;

                if (on)
                {
                    if (supportedFlashModes.Contains(Android.Hardware.Camera.Parameters.FlashModeTorch))
                        flashMode = Android.Hardware.Camera.Parameters.FlashModeTorch;
                    else if (supportedFlashModes.Contains(Android.Hardware.Camera.Parameters.FlashModeOn))
                        flashMode = Android.Hardware.Camera.Parameters.FlashModeOn;
                }
                else
                {
                    if (supportedFlashModes.Contains(Android.Hardware.Camera.Parameters.FlashModeOff))
                        flashMode = Android.Hardware.Camera.Parameters.FlashModeOff;
                }

                if (!string.IsNullOrEmpty(flashMode))
                {
                    p.FlashMode = flashMode;
                    camera.SetParameters(p);
                }
            }
            catch(Exception ex)
            {
                Method_Android.NotificationException(ex); 
            }
        }

        Android.Hardware.Camera.CameraInfo cameraInfo = new Android.Hardware.Camera.CameraInfo();



        int camera_preview_pos = 0;

        public void SiwtchCamera()
        {
            try
            {
                StopCamera();

                if (currentFacing == Android.Hardware.CameraFacing.Front)
                    currentFacing = Android.Hardware.CameraFacing.Back;
                else
                    currentFacing = Android.Hardware.CameraFacing.Front;

                {
                    int cameraCount = Android.Hardware.Camera.NumberOfCameras;
                    int cameraId = 0;
                    for (int camIdx = 0; camIdx < cameraCount; camIdx++)
                    {
                        Android.Hardware.Camera.GetCameraInfo(camIdx, cameraInfo);
                        if (cameraInfo.Facing == currentFacing)
                        {
                            camera = Android.Hardware.Camera.Open(camIdx);
                            cameraId = camIdx;
                            currentCameraId = camIdx;
                            break;
                        }
                    }

                    if (camera == null)
                        { camera = Android.Hardware.Camera.Open(); currentCameraId = 0; }


                    var parameters = camera.GetParameters();

                    // Find the preview aspect ratio that is closest to the surface aspect
                    //var previewSize = parameters.SupportedPreviewSizes
                    //                            .OrderBy(s => Math.Abs(s.Width / (decimal)s.Height - aspect))
                    //                            .First();


                    var previewSize = ChoosePreviewSize(parameters);

                    int bitsperpixel = ImageFormat.GetBitsPerPixel(parameters.PreviewFormat);
                    int byteperpixel = bitsperpixel / 8;


                    camera_buffer = null;
                    camera_buffer = new byte[(previewSize.Width * previewSize.Height) * 2];

                    parameters.SetPreviewSize(previewSize.Width, previewSize.Height);
                parameters.PreviewFormat = ImageFormatType.Nv21;
                    camera.SetParameters(parameters);
                    camera.SetPreviewTexture(_surface);
                    StartCamera();
                }
            }
            catch(Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        public void QualityUp()
        {
            quality += 10;
            if (quality > 100)
                quality = 100;

            ApplyQuality();
            qualityUp.Text = quality.ToString();
        }

        public void QualityDown()
        {
            quality -= 10;
            if (quality < 10)
                quality = 10;

            ApplyQuality();
            qualityUp.Text = quality.ToString();
        }

        void AddImageView(int pos, int width, int height)
        {
            ///////////////////////////////////////////////////////////////////////////////
            var imageView = new ImageView(Context);

            RelativeLayout.LayoutParams imageViewParams = new RelativeLayout.LayoutParams(
             RelativeLayout.LayoutParams.WrapContent,
             RelativeLayout.LayoutParams.WrapContent);
            imageViewParams.Height = height;
            imageViewParams.Width = width;

            imageView.Rotation = 0;
            imageView.LayoutParameters = imageViewParams;
            imageView.SetScaleType(ImageView.ScaleType.FitXy);
            mainLayout.AddView(imageView);
            imageViewDic.Add(pos, imageView);
            ///////////////////////////////////////////////////////////////////////////////
        }

        //버튼 안보이게 하기
        bool disable_button = false;

        void SetupUserInterface()
        {
            try
            {
                var metrics = Resources.DisplayMetrics;

                half_width = metrics.WidthPixels / 2;
                half_height = metrics.HeightPixels / 4;


                mainLayout = new RelativeLayout(Context);
                mainLayout.SetBackgroundColor(Color.Black);
                mainLayout.KeepScreenOn = true;     // 카메라 송신 중 화면 꺼짐 방지

                /////////////////////////////////////////////////////////////////////////////////
                liveView = new TextureView(Context);

                RelativeLayout.LayoutParams liveViewParams = new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.MatchParent,
                    RelativeLayout.LayoutParams.MatchParent);

                liveViewParams.Height = half_height;
                liveViewParams.Width = half_width;
                liveView.LayoutParameters = liveViewParams;
                mainLayout.AddView(liveView);

                //TextView textview1 = new TextView(Context);
                //textview1.Text = "";
                //textview1.SetX(half_width / 2);
                //textview1.SetY(half_height + 10);
                //textview1.SetTextColor(Color.White);
                //mainLayout.AddView(textview1);
                ///////////////////////////////////////////////////////////////////////////////

                ///////////////////////////////////////////////////////////////////////////////
                AddImageView(0);
                AddImageView(1);
                AddImageView(2);
                AddImageView(3);
                AddImageView(4);
                AddImageView(5);

                //중앙 스크린
                AddImageView(6, metrics.WidthPixels, half_height * 2);

                ///////////////////////////////////////////////////////////////////////////////
                textViewMain = new TextView(Context);
                RelativeLayout.LayoutParams TextViewParams = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WrapContent,
                RelativeLayout.LayoutParams.WrapContent);
                textViewMain.LayoutParameters = TextViewParams;
                textViewMain.Text = "123124";
                textViewMain.SetTextColor(Color.White);
                textViewMain.Click += async (s, e) =>
                {
                    textViewMain.Text = "";
                };

                if (disable_button == false)
                    mainLayout.AddView(textViewMain);
                ///////////////////////////////////////////////////////////////////////////////
                ///

                ///////////////////////////////////////////////////////////////////////////////
                mainScreenButton = new Button(Context);
                RelativeLayout.LayoutParams ButtonParams = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WrapContent,
                 RelativeLayout.LayoutParams.WrapContent);
                mainScreenButton.LayoutParameters = ButtonParams;
                mainScreenButton.Text = "Hide";
                mainScreenButton.Click += async (s, e) =>
                {
                    ImageView view;
                    if (imageViewDic.TryGetValue(6, out view) == true)
                    {
                        if (view.Visibility == ViewStates.Visible)
                        {
                            view.Visibility = ViewStates.Invisible;
                            mainScreenButton.Text = "Show";
                        }
                        else
                        {
                            view.Visibility = ViewStates.Visible;
                            mainScreenButton.Text = "Hide";
                        }
                    }
                };
                if (disable_button == false)
                    mainLayout.AddView(mainScreenButton);

                ///////////////////////////////////////////////////////////////////////////////
                qualityUp = new Button(Context);
                qualityUp.LayoutParameters = ButtonParams;
                qualityUp.Text = "Up";
                qualityUp.Click += async (s, e) =>
                {
                    QualityUp();

                };
                if (disable_button == false)
                    mainLayout.AddView(qualityUp);
                ///////////////////////////////////////////////////////////////////////////////
                qualityDown = new Button(Context);
                qualityDown.LayoutParameters = ButtonParams;
                qualityDown.Text = "Down";
                qualityDown.Click += async (s, e) =>
                {
                    QualityDown();
                };
                if (disable_button == false)
                    mainLayout.AddView(qualityDown);
                ///////////////////////////////////////////////////////////////////////////////
                exitButton = new Button(Context);
                exitButton.LayoutParameters = ButtonParams;
                exitButton.Text = "EXIT";
                exitButton.Click += async (s, e) =>
                {
                    MainThread.BeginInvokeOnMainThread(() =>
                    {
                        PopupNavigation.Instance.PopAsync();
                    });
                };
                if (disable_button == false)
                    mainLayout.AddView(exitButton);
                ////////////////////////////////////////////////////////////DrawLayout///////////////////
                switchButton = new Button(Context);
                switchButton.LayoutParameters = ButtonParams;
                switchButton.Text = "Switch";
                switchButton.Click += async (s, e) =>
                {
                    SiwtchCamera();
                };
                if (disable_button == false)
                    mainLayout.AddView(switchButton);

                ////////////////////////////////////////////////////////////DrawLayout///////////////////

                AddView(mainLayout);
            }
            catch(Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }




        protected override void OnLayout(bool changed, int l, int t, int r, int b)
        {
            base.OnLayout(changed, l, t, r, b);
            if (!changed)
                return;

            var msw = MeasureSpec.MakeMeasureSpec(r - l, MeasureSpecMode.Exactly);
            var msh = MeasureSpec.MakeMeasureSpec(b - t, MeasureSpecMode.Exactly);
            mainLayout.Measure(msw, msh);
            mainLayout.Layout(0, 0, r - l, b - t);

            var metrics = Resources.DisplayMetrics;


            ////내화면
            //liveView.SetX(0);
            //liveView.SetY(0);

            int posx = 1, posy = 0;
            foreach (var image in imageViewDic)
            {
                image.Value.SetX(posx % 2 == 0 ? 0 : half_width);
                image.Value.SetY((half_height * posy));

                //마지막 뷰는 0으로 고정 하단 큰뷰
                if (posx == 7)
                {
                    image.Value.SetX(0);
                    image.Value.SetY((half_height * 1));
                }

                posx++;
                posy = posx / 2;
            }


            textViewMain.SetX(half_width);
            textViewMain.SetY(metrics.HeightPixels - 70);

            qualityUp.SetX(half_width);
            qualityUp.SetY(metrics.HeightPixels - 300);

            qualityDown.SetX(half_width + 250);
            qualityDown.SetY(metrics.HeightPixels - 300);

            mainScreenButton.SetX(half_width - 200);
            mainScreenButton.SetY(metrics.HeightPixels - 200);

            exitButton.SetX(0);
            exitButton.SetY(metrics.HeightPixels - 100);

            switchButton.SetX(half_width + 250);
            switchButton.SetY(metrics.HeightPixels - 200);
        }


        async void Element_OnControl(string parameter, Action<string> action)
        {

            switch (parameter)
            {
                case "switch_camera":
                    SiwtchCamera();
                    break;
                case "Flash":
                    {
                        Torch(isFlashOn);

                        isFlashOn = (isFlashOn == true ? false : true);
                    }
                    break;
                case "MIC":
                    // 시청자의 MIC 버튼: 카메라 쪽 음성 송신 켜기/끄기 (기본 켜짐)
                    avSender.SetAudioEnabled(!avSender.AudioEnabled);
                    break;
            }

        }

        public void SetupEventHandlers()
        {
            liveView.SurfaceTextureListener = this;
        }

        public override bool OnKeyDown(Keycode keyCode, KeyEvent e)
        {
            if (keyCode == Keycode.Back)
            {
                //var page = Element as CameraPage;

                //page.Close();
            }
            return base.OnKeyDown(keyCode, e);
        }

        public async Task<byte[]> TakePhoto()
        {
            camera.StopPreview();
            var ratio = ((decimal)Height) / Width;
            var image = Bitmap.CreateBitmap(liveView.Bitmap, 0, 0, liveView.Bitmap.Width, (int)(liveView.Bitmap.Width * ratio));
            byte[] imageBytes = null;
            using (var imageStream = new System.IO.MemoryStream())
            {
                await image.CompressAsync(Bitmap.CompressFormat.Jpeg, 50, imageStream);
                image.Recycle();
                imageBytes = imageStream.ToArray();
            }
            camera.StartPreview();
            return imageBytes;
        }

        private void StopCamera()
        {
            try
            {
                avSender.Stop();

                camera?.SetPreviewCallbackWithBuffer(null);
                camera?.StopPreview();
                camera?.Release();
                camera = null;

                camera_buffer = null;
            }
            catch(Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        private void SetDisplayOrientation()
        {
            var rotation = this.Activity.WindowManager.DefaultDisplay.Rotation;
            int degrees = 0;
            switch (rotation)
            {
                case SurfaceOrientation.Rotation0:
                    degrees = 0;
                    break;
                case SurfaceOrientation.Rotation90:
                    degrees = 90;
                    break;
                case SurfaceOrientation.Rotation180:
                    degrees = 180;
                    break;
                case SurfaceOrientation.Rotation270:
                    degrees = 270;
                    break;
            }
            int result;
            if (cameraInfo.Facing == Android.Hardware.CameraFacing.Front)
            {
                result = (cameraInfo.Orientation + degrees) % 360;
                result = (360 - result) % 360; // compensate the mirror
            }
            else
            {   // back-facing
                result = (cameraInfo.Orientation - degrees + 360) % 360;
            }
            camera.SetDisplayOrientation(result);
        }


        public byte[] camera_buffer;
        private void StartCamera()
        {
            try
            {
                camera.AddCallbackBuffer(camera_buffer);
                camera.SetPreviewCallbackWithBuffer(new mPreviewCallback(this));
                camera.StartPreview();

                StartSender();

                //SetDisplayOrientation();
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        #region TextureView.ISurfaceTextureListener implementations

        public Android.Hardware.CameraFacing currentFacing;
        SurfaceTexture _surface;
        public void OnSurfaceTextureAvailable(SurfaceTexture surface, int width, int height)
        {
            try
            {
                _surface = surface;
                {
                    int cameraCount = Android.Hardware.Camera.NumberOfCameras;
                    int cameraId = 0;
                    Android.Hardware.Camera.CameraInfo cameraInfo = new Android.Hardware.Camera.CameraInfo();
                    for (int camIdx = 0; camIdx < cameraCount; camIdx++)
                    {
                        Android.Hardware.Camera.GetCameraInfo(camIdx, cameraInfo);
                        if (cameraInfo.Facing == Android.Hardware.CameraFacing.Front)
                        {
                            camera = Android.Hardware.Camera.Open(camIdx);

                            currentFacing = Android.Hardware.CameraFacing.Front;
                            cameraId = camIdx;
                            currentCameraId = camIdx;
                            break;
                        }
                    }

                    if (camera == null)
                        { camera = Android.Hardware.Camera.Open(); currentCameraId = 0; }
                }

                if(camera == null)
                {
                    return;
                }


                var parameters = camera.GetParameters();
                if (parameters == null)
                    return;


                var aspect = ((decimal)height) / ((decimal)width);

                // Find the preview aspect ratio that is closest to the surface aspect
                var previewSize = ChoosePreviewSize(parameters);

                //var previewSize = parameters.SupportedPreviewSizes[2];
                //     mainLayout.LayoutParameters.Height = previewSize.Height;
                //     mainLayout.LayoutParameters.Width = previewSize.Width;

                int bitsperpixel = ImageFormat.GetBitsPerPixel(parameters.PreviewFormat);
                float byteperpixel = bitsperpixel / 8;

          
                camera_buffer = null;
                camera_buffer = new byte[(previewSize.Width * previewSize.Height) * 2];

                parameters.SetPreviewSize(previewSize.Width, previewSize.Height);
                parameters.PreviewFormat = ImageFormatType.Nv21;
                camera.SetParameters(parameters);
                camera.SetPreviewTexture(surface);
                StartCamera();

                ////caemra page render
                //Task.Run(() =>
                //{
                //    NetProcess.JpegStream.Clear();

                //    DateTime chk = DateTime.Now;
                //    while (isDestroy == false)
                //    {
                //        try
                //        {
                //            if (NetProcess.JpegStream.Count == 0)
                //                continue;

                //            if (chk < DateTime.Now)
                //            {
                //                exitButton.Text = "exit";

                //                chk = DateTime.Now.AddSeconds(3);
                //            }



                //            StreamWrapper ms;
                //            while (NetProcess.JpegStream.TryDequeue(out ms) == true)
                //            {
                //                if (ms == null)
                //                    continue;

                //                var bitmap = BitmapFactory.DecodeByteArray(ms?.stream.ToArray(), 0, ms.stream.ToArray().Length);

                //                MainThread.BeginInvokeOnMainThread(() =>
                //                {

                //                    ImageView imageView;
                //                    if (imageViewDic.TryGetValue(ms.pos, out imageView) == true)
                //                        imageView?.SetImageBitmap(bitmap);
                //                    else
                //                    {
                //                        AddImageView(ms.pos);

                //                        if (imageViewDic.TryGetValue(ms.pos, out imageView) == true)
                //                            imageView?.SetImageBitmap(bitmap);
                //                    }


                //                    //제일 하단 큰 스크린

                //                    if (ms.pos == target_pos)
                //                    {
                //                        ImageView imageView2;
                //                        if (imageViewDic.TryGetValue(6, out imageView2) == true)
                //                            imageView2?.SetImageBitmap(bitmap);
                //                        else
                //                        {
                //                            AddImageView(ms.pos);

                //                            if (imageViewDic.TryGetValue(6, out imageView2) == true)
                //                                imageView2?.SetImageBitmap(bitmap);
                //                        }
                //                    }

                //                });
                //            }


                //            Thread.Sleep(1);

                //        }
                //        catch (Exception e)
                //        {
                //            Method_Android.NotificationException(e.Message + e.Source);
                //        }
                //    }
                //});


                //caemra page render
                //Task.Run(() =>
                //{
                //    //오디오는 임시 주석 처리
                //    //2022-10-24
                //    audiomgr?.record();
                //});


                //Task.Run(() =>
                //{
                //    while (isDestroy == false)
                //    {
                //        StreamWrapper ms;
                //        if (NetProcess.AudioStream.TryDequeue(out ms) == true)
                //        {
                //            if (ms == null)
                //                continue;

                //            audiomgr?.play(ms.stream.ToArray());

                //        }

                //        Thread.Sleep(1);
                //    }

                //});

            }
            catch(Exception ex)
            {
                Method_Android.NotificationException(ex);
            }

        }

        // used to marshal back to UI thread
        private SynchronizationContext _context;


        public bool OnSurfaceTextureDestroyed(Android.Graphics.SurfaceTexture surface)
        {

            try
            {
                isDestroy = true;

                StopCamera();
                Thread.Sleep(500);

                audiomgr?.Clear();

                Torch(false);

                Frames.Clear();

               
            }
            catch(Exception ex)
            {
                Method_Android.NotificationException(ex);
            }

            return true;
        }

        public void OnSurfaceTextureSizeChanged(Android.Graphics.SurfaceTexture surface, int width, int height)
        {
        }

        public void OnSurfaceTextureUpdated(Android.Graphics.SurfaceTexture surface)
        {
        }
        #endregion
    }


}