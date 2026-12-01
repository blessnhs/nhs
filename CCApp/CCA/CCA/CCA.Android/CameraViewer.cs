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
using DependencyHelper.Droid;
using FFMediaToolkit;
using FFMediaToolkit.Encoding;
using System.IO;
using FFMediaToolkit.Graphics;
using System.Drawing;


[assembly: Xamarin.Forms.ExportRenderer(typeof(CameraViewer), typeof(CameraViewerRenderer))]
namespace FullCameraApp.Droid
{


    public class CameraViewerRenderer : PageRenderer, TextureView.ISurfaceTextureListener
    {
        public CameraViewerRenderer(Context context) : base(context)
        {
            NetProcess.JpegStream.Clear();
            NetProcess.AudioStream.Clear();

            player.FormatChanged += (w, h, r) => MainThread.BeginInvokeOnMainThread(UpdateVideoTransform);
        }

        // H.264 + AAC 재생
        AvStreamPlayer player = new AvStreamPlayer();
        TextureView videoView;
        Android.Views.Surface videoSurface;

        protected override void OnDetachedFromWindow()
        {
            isDestroy = true;
            player.Stop();
            base.OnDetachedFromWindow();
        }

        RelativeLayout mainLayout;

        List<Button> alignList = new List<Button>();

        AudioManagerM audiomgr = new AudioManagerM();
        ImageView imageView;

        Activity Activity => this.Context as Activity;

        CameraViewer page;

        volatile bool isDestroy = false;

        int Rotate = 0;

        protected override void OnElementChanged(ElementChangedEventArgs<Xamarin.Forms.Page> e)
        {
            base.OnElementChanged(e);

            page = (CameraViewer)e.NewElement;


            SetupUserInterface();
            SetUpPlayTask();

        }

        int half_width;
        int half_height;


        void AddImageView(int pos)
        {
            ///////////////////////////////////////////////////////////////////////////////
            imageView = new ImageView(Context);


            RelativeLayout.LayoutParams imageViewParams = new RelativeLayout.LayoutParams(
             RelativeLayout.LayoutParams.WrapContent,
             RelativeLayout.LayoutParams.WrapContent);
            imageViewParams.Height = half_height;
            imageViewParams.Width = half_width;

            imageView.Rotation = 0;
            imageView.LayoutParameters = imageViewParams;
            imageView.SetScaleType(ImageView.ScaleType.FitXy);
            mainLayout.AddView(imageView);
            ///////////////////////////////////////////////////////////////////////////////
        }


        void AddImageView(int width, int height)
        {
            ///////////////////////////////////////////////////////////////////////////////
            imageView = new ImageView(Context);

            RelativeLayout.LayoutParams imageViewParams = new RelativeLayout.LayoutParams(
             RelativeLayout.LayoutParams.WrapContent,
             RelativeLayout.LayoutParams.WrapContent);
            imageViewParams.Height = height;
            imageViewParams.Width = width;

            imageView.Rotation = 0;
            imageView.LayoutParameters = imageViewParams;
            mainLayout.AddView(imageView);
            ///////////////////////////////////////////////////////////////////////////////
        }

        void SetupUserInterface()
        {
            try
            {
                var metrics = Resources.DisplayMetrics;

                half_width = metrics.WidthPixels / 2;
                half_height = metrics.HeightPixels / 4;


                mainLayout = new RelativeLayout(Context);
                mainLayout.SetBackgroundColor(Android.Graphics.Color.Black);
                mainLayout.KeepScreenOn = true;     // 시청 중 화면 꺼짐 방지

                /////////////////////////////////////////////////////////////////////////////////
                // 중앙 스크린: H.264 영상 (TextureView)
                videoView = new TextureView(Context);
                videoView.LayoutParameters = new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.MatchParent,
                    RelativeLayout.LayoutParams.MatchParent);
                videoView.SurfaceTextureListener = this;
                mainLayout.AddView(videoView);

                // 구버전 카메라(JPEG) 호환용 이미지 뷰 (위에 겹침, JPEG 가 올 때만 그려짐)
                AddImageView(metrics.WidthPixels, metrics.HeightPixels);

                ///////////////////////////////////////////////////////////////////////////////
                Button batteryGageButton = new Button(Context);
                RelativeLayout.LayoutParams ViewParams = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WrapContent,
                RelativeLayout.LayoutParams.WrapContent);
                batteryGageButton.LayoutParameters = ViewParams;
                batteryGageButton.Text = "0%";
                batteryGageButton.Click += async (s, e) =>
                {
                };
                mainLayout.AddView(batteryGageButton);
                alignList.Add(batteryGageButton);
                ///////////////////////////////////////////////////////////////////////////////
                ///////////////////////////////////////////////////////////////////////////////
                Button MICButton = new Button(Context);
                MICButton.Text = "MIC";
                MICButton.Click += async (s, e) =>
                {
                    NetProcess.SendCameraControl(page.MachinId, page.PlayerId, CameraControlType.Mic);
                    MICButton.Text = (MICButton.Text == "OFF" ? "ON" : "OFF");
                };
                alignList.Add(MICButton);
                mainLayout.AddView(MICButton);
                ///////////////////////////////////////////////////////////////////////////////            ///
                Button switchButton = new Button(Context); ;
                switchButton.Text = "Switch";
                switchButton.Click += async (s, e) =>
                {
                    NetProcess.SendCameraControl(page.MachinId, page.PlayerId, CameraControlType.SwitchCamera);
                };
                alignList.Add(switchButton);
                mainLayout.AddView(switchButton);
                ///////////////////////////////////////////////////////////////////////////////
                Button flashButton = new Button(Context);
                flashButton.Text = "Flash";
                if (page.IsP2P == true)
                    flashButton.Text = "P_Flash";
                else
                    flashButton.Text = "R_Flash";

                flashButton.Click += async (s, e) =>
                {
                    NetProcess.SendCameraControl(page.MachinId, page.PlayerId, CameraControlType.Flash);
                };      

                alignList.Add(flashButton);
                mainLayout.AddView(flashButton);
                ///////////////////////////////////////////////////////////////////////////////
                Button exitButton = new Button(Context);
                exitButton.LayoutParameters = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WrapContent,
                RelativeLayout.LayoutParams.WrapContent);
                exitButton.Text = "EXIT";
                exitButton.Click += async (s, e) =>
                {
                    PopupNavigation.Instance.PopAsync();
                };

                alignList.Add(exitButton);
                mainLayout.AddView(exitButton);
                ///////////////////////////////////////////////////////////////////////////////
                Button RotateRButton = new Button(Context);
                RotateRButton.LayoutParameters = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WrapContent,
                RelativeLayout.LayoutParams.WrapContent);
                RotateRButton.Text = "90";
                RotateRButton.Click += async (s, e) =>
                {
                    Rotate += 90;
                    UpdateVideoTransform();
                };

                alignList.Add(RotateRButton);
                mainLayout.AddView(RotateRButton);
                ///////////////////////////////////////////////////////////////////////////////
                Button RotateLButton = new Button(Context);
                RotateLButton.LayoutParameters = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WrapContent,
                RelativeLayout.LayoutParams.WrapContent);
                RotateLButton.Text = "-90";
                RotateLButton.Click += async (s, e) =>
                {
                    Rotate -= 90;
                    UpdateVideoTransform();
                };

                alignList.Add(RotateLButton);
                mainLayout.AddView(RotateLButton);
                ////////////////////////////////////////////////////////////DrawLayout///////////////////               ////////////////////////////////////////////////////////////DrawLayout///////////////////
                AddView(mainLayout);
            }
            catch (Exception e)
            {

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

            int screen_width = half_width + half_width;
            int screen_height = half_height + half_height;

          
            //한줄에 몇개 보여줄지
            int displayLineObjectCount = 4;

            //스크린을 나눈 크기
            int divide_screen_by_button_count = (int)screen_width / displayLineObjectCount;
            int button_width = divide_screen_by_button_count;

            int ypoisition = metrics.HeightPixels - 100;

            int i = 0;
            foreach (var button in alignList)
            {
                int current_x_position = (divide_screen_by_button_count * i);
                button.SetX(current_x_position);
                button.SetY(ypoisition);
                button.SetWidth(divide_screen_by_button_count);

                i++;

                if ((i % displayLineObjectCount) == 0)
                {
                    ypoisition -= 100;
                    i = 0;
                }
            }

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
   
        public void SetUpPlayTask()
        {
            Rotate = 0;

            // 구버전 카메라(JPEG, BITMAP_MESSAGE) 호환 경로.
            // 예전엔 20장이 쌓일 때까지 기다렸다가 장당 30~400ms 씩 쉬어서 끊겼다 → 도착하는 대로 15fps 로, 밀리면 최신 프레임으로 건너뜀
            Task.Run(() =>
            {
                NetProcess.JpegStream.Clear();
                Android.Graphics.Bitmap shown = null;

                while (isDestroy == false)
                {
                    try
                    {
                        StreamWrapper ms;
                        if (NetProcess.JpegStream.TryDequeue(out ms) == false || ms == null)
                        {
                            Thread.Sleep(10);
                            continue;
                        }

                        // 3장 넘게 밀려 있으면 최신 것만
                        StreamWrapper newer;
                        while (NetProcess.JpegStream.Count > 3 && NetProcess.JpegStream.TryDequeue(out newer))
                            ms = newer ?? ms;

                        var bytes = ms.stream.ToArray();
                        var bitmap = BitmapFactory.DecodeByteArray(bytes, 0, bytes.Length);   // 디코딩은 백그라운드에서
                        if (bitmap != null)
                        {
                            var prev = shown;
                            shown = bitmap;
                            MainThread.BeginInvokeOnMainThread(() =>
                            {
                                if (isDestroy) return;
                                imageView?.SetImageBitmap(bitmap);
                                if (imageView != null) imageView.Rotation = Rotate;
                                prev?.Recycle();
                            });
                        }

                        Thread.Sleep(NetProcess.JpegStream.Count > 1 ? 33 : 66);
                    }
                    catch (Exception ex)
                    {
                        Method_Android.NotificationException(ex);
                        Thread.Sleep(100);
                    }
                }
            });

            // 상태 표시 (배터리 / 재생 프레임)
            Xamarin.Forms.Device.StartTimer(TimeSpan.FromSeconds(1), () =>
            {
                if (isDestroy)
                    return false;
                if (alignList.Count > 0)
                    alignList[0].Text = (page?.TargetBatteryLevel ?? "0") + "%";
                return true;
            });
        }

        // ---------------- H.264 + AAC (AvStreamPlayer) ----------------
        public void OnSurfaceTextureAvailable(Android.Graphics.SurfaceTexture surfaceTexture, int width, int height)
        {
            try
            {
                videoSurface = new Android.Views.Surface(surfaceTexture);
                player.Start(videoSurface);
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        public bool OnSurfaceTextureDestroyed(Android.Graphics.SurfaceTexture surfaceTexture)
        {
            isDestroy = true;
            player.Stop();
            videoSurface?.Release();
            videoSurface = null;
            return true;
        }

        public void OnSurfaceTextureSizeChanged(Android.Graphics.SurfaceTexture surfaceTexture, int width, int height)
        {
            UpdateVideoTransform();
        }

        public void OnSurfaceTextureUpdated(Android.Graphics.SurfaceTexture surfaceTexture)
        {
        }

        // 영상 회전(카메라 센서 방향 + 사용자 90/-90 버튼)과 화면 비율에 맞게 TextureView 를 변환
        void UpdateVideoTransform()
        {
            if (videoView == null || player.VideoWidth <= 0 || player.VideoHeight <= 0)
                return;

            float vw = videoView.Width, vh = videoView.Height;
            if (vw <= 0 || vh <= 0)
                return;

            int rot = ((player.VideoRotation + Rotate) % 360 + 360) % 360;
            float w = player.VideoWidth, h = player.VideoHeight;
            bool swap = rot == 90 || rot == 270;
            float scale = swap ? Math.Min(vw / h, vh / w) : Math.Min(vw / w, vh / h);

            var m = new Android.Graphics.Matrix();
            m.SetScale(w * scale / vw, h * scale / vh, vw / 2, vh / 2);
            m.PostRotate(rot, vw / 2, vh / 2);
            videoView.SetTransform(m);
        }
    }

}


