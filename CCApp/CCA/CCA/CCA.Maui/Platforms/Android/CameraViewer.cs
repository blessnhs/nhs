using Button = Android.Widget.Button;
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
using Microsoft.Maui.Controls.Compatibility.Platform.Android;
using CCA.Navigation;

using CCA.Page;
using CCA;
using CCA.Droid;
using DependencyHelper.Droid;
using System.IO;
using System.Drawing;



namespace FullCameraApp.Droid
{


    public class CameraViewerRenderer : PageRenderer, TextureView.ISurfaceTextureListener
    {
        public CameraViewerRenderer(Context context) : base(context)
        {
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

        // 상단: 상태(배터리/수신 경로) + 닫기, 하단: 조작 버튼 바
        TextView statusText;
        Button micButton;
        bool micOn = true;      // 카메라는 마이크 켜짐으로 시작 (AvStreamSender 기본값)


        Activity Activity => this.Context as Activity;

        CameraViewer page;

        volatile bool isDestroy = false;

        int Rotate = 0;

        protected override void OnElementChanged(Microsoft.Maui.Controls.Platform.ElementChangedEventArgs<Microsoft.Maui.Controls.Page> e)
        {
            base.OnElementChanged(e);

            page = (CameraViewer)e.NewElement;


            SetupUserInterface();
            SetUpPlayTask();

        }

        // ---------------- UI ----------------
        static readonly Android.Graphics.Color BarColor = Android.Graphics.Color.Argb(150, 0, 0, 0);
        static readonly Android.Graphics.Color ButtonColor = Android.Graphics.Color.Argb(70, 255, 255, 255);
        static readonly Android.Graphics.Color ButtonOffColor = Android.Graphics.Color.Argb(200, 211, 47, 47);

        int Dp(float dp)
        {
            return (int)(dp * Resources.DisplayMetrics.Density + 0.5f);
        }

        Android.Graphics.Drawables.GradientDrawable Rounded(Android.Graphics.Color color, float radiusDp)
        {
            var d = new Android.Graphics.Drawables.GradientDrawable();
            d.SetColor(color);
            d.SetCornerRadius(Dp(radiusDp));
            return d;
        }

        // 하단 바의 버튼 하나: 같은 너비(weight 1), 둥근 반투명 배경, 흰 글씨
        Button MakeBarButton(LinearLayout bar, string text, Action onClick)
        {
            var b = new Button(Context);
            b.Text = text;
            b.SetTextColor(Android.Graphics.Color.White);
            b.SetTextSize(Android.Util.ComplexUnitType.Sp, 13);
            b.SetAllCaps(false);
            b.SetSingleLine(true);
            b.SetPadding(Dp(4), 0, Dp(4), 0);
            b.SetMinWidth(0);
            b.SetMinimumWidth(0);
            b.SetMinHeight(0);
            b.SetMinimumHeight(0);
            NoShadow(b);
            b.Background = Rounded(ButtonColor, 12);
            b.Click += (s, e) => onClick();

            var lp = new LinearLayout.LayoutParams(0, Dp(48), 1f);
            lp.SetMargins(Dp(4), 0, Dp(4), 0);
            b.LayoutParameters = lp;
            bar.AddView(b);
            return b;
        }

        // 기본 버튼 그림자/눌림 애니메이션 제거 (API 21+, minSdk 19 라 확인)
        static void NoShadow(Button b)
        {
            if (Android.OS.Build.VERSION.SdkInt >= Android.OS.BuildVersionCodes.Lollipop)
                b.StateListAnimator = null;
        }

        void UpdateMicButton()
        {
            if (micButton == null)
                return;
            micButton.Text = micOn ? "마이크 켜짐" : "마이크 꺼짐";
            micButton.Background = Rounded(micOn ? ButtonColor : ButtonOffColor, 12);
        }

        void SetupUserInterface()
        {
            try
            {
                mainLayout = new RelativeLayout(Context);
                mainLayout.SetBackgroundColor(Android.Graphics.Color.Black);
                mainLayout.KeepScreenOn = true;     // 시청 중 화면 꺼짐 방지

                // 중앙: H.264 영상 (TextureView, 전체 화면)
                videoView = new TextureView(Context);
                videoView.LayoutParameters = new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.MatchParent,
                    RelativeLayout.LayoutParams.MatchParent);
                videoView.SurfaceTextureListener = this;
                mainLayout.AddView(videoView);

                // ---- 상단 바: [상태]                [✕] ----
                var top = new LinearLayout(Context);
                top.Orientation = Android.Widget.Orientation.Horizontal;
                top.SetGravity(GravityFlags.CenterVertical);
                top.SetPadding(Dp(12), Dp(10), Dp(12), Dp(10));
                top.SetBackgroundColor(BarColor);
                var topLp = new RelativeLayout.LayoutParams(RelativeLayout.LayoutParams.MatchParent, RelativeLayout.LayoutParams.WrapContent);
                topLp.AddRule(LayoutRules.AlignParentTop);
                top.LayoutParameters = topLp;

                statusText = new TextView(Context);
                statusText.SetTextColor(Android.Graphics.Color.White);
                statusText.SetTextSize(Android.Util.ComplexUnitType.Sp, 14);
                statusText.SetPadding(Dp(10), Dp(4), Dp(10), Dp(4));
                statusText.Background = Rounded(ButtonColor, 12);
                statusText.Text = "배터리 -   ·  연결 중";
                top.AddView(statusText, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WrapContent, LinearLayout.LayoutParams.WrapContent));

                // 남는 공간을 채워서 닫기 버튼을 오른쪽 끝으로
                var spacer = new Android.Views.View(Context);
                top.AddView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));

                var closeButton = new Button(Context);
                closeButton.Text = "✕";
                closeButton.SetTextColor(Android.Graphics.Color.White);
                closeButton.SetTextSize(Android.Util.ComplexUnitType.Sp, 18);
                closeButton.SetPadding(0, 0, 0, 0);
                closeButton.SetMinWidth(0);
                closeButton.SetMinimumWidth(0);
                closeButton.SetMinHeight(0);
                closeButton.SetMinimumHeight(0);
                NoShadow(closeButton);
                var closeBg = new Android.Graphics.Drawables.GradientDrawable();
                closeBg.SetShape(Android.Graphics.Drawables.ShapeType.Oval);
                closeBg.SetColor(ButtonColor);
                closeButton.Background = closeBg;
                closeButton.Click += (s, e) => PopupNavigation.Instance.PopAsync();
                top.AddView(closeButton, new LinearLayout.LayoutParams(Dp(40), Dp(40)));

                mainLayout.AddView(top);

                // ---- 하단 바: [마이크] [카메라 전환] [플래시] [↺] [↻] ----
                var bottom = new LinearLayout(Context);
                bottom.Orientation = Android.Widget.Orientation.Horizontal;
                bottom.SetGravity(GravityFlags.CenterVertical);
                bottom.SetPadding(Dp(8), Dp(10), Dp(8), Dp(10));
                bottom.Background = Rounded(BarColor, 20);
                var bottomLp = new RelativeLayout.LayoutParams(RelativeLayout.LayoutParams.MatchParent, RelativeLayout.LayoutParams.WrapContent);
                bottomLp.AddRule(LayoutRules.AlignParentBottom);
                bottomLp.SetMargins(Dp(12), 0, Dp(12), Dp(24));
                bottom.LayoutParameters = bottomLp;

                micButton = MakeBarButton(bottom, "", () =>
                {
                    NetProcess.SendCameraControl(page.MachinId, page.PlayerId, CameraControlType.Mic);
                    micOn = !micOn;
                    UpdateMicButton();
                });
                UpdateMicButton();

                MakeBarButton(bottom, "카메라 전환", () =>
                    NetProcess.SendCameraControl(page.MachinId, page.PlayerId, CameraControlType.SwitchCamera));

                MakeBarButton(bottom, "플래시", () =>
                    NetProcess.SendCameraControl(page.MachinId, page.PlayerId, CameraControlType.Flash));

                MakeBarButton(bottom, "↺ 90°", () =>
                {
                    Rotate -= 90;
                    UpdateVideoTransform();
                });

                MakeBarButton(bottom, "↻ 90°", () =>
                {
                    Rotate += 90;
                    UpdateVideoTransform();
                });

                mainLayout.AddView(bottom);

                AddView(mainLayout);
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        protected override void OnLayout(bool changed, int l, int t, int r, int b)
        {
            base.OnLayout(changed, l, t, r, b);

            // 위치는 RelativeLayout 규칙(상단/하단 고정)이 정한다. 여기서는 전체 크기만 맞춘다
            var msw = MeasureSpec.MakeMeasureSpec(r - l, MeasureSpecMode.Exactly);
            var msh = MeasureSpec.MakeMeasureSpec(b - t, MeasureSpecMode.Exactly);
            mainLayout.Measure(msw, msh);
            mainLayout.Layout(0, 0, r - l, b - t);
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

            // 상태 표시 (배터리 / 재생 프레임)
            Microsoft.Maui.Controls.Device.StartTimer(TimeSpan.FromSeconds(1), () =>
            {
                if (isDestroy)
                    return false;
                // 배터리 + 수신 경로 (다이렉트 = 카메라에 직접 접속, UDP = Front UDP 중계, 릴레이 = HUB TCP 경유)
                if (statusText != null)
                {
                    string battery = string.IsNullOrEmpty(page?.TargetBatteryLevel) ? "-" : page.TargetBatteryLevel + "%";
                    bool direct = DirectViewer.Active;
                    bool udp = !direct && UdpLink.ViewerActive;
                    string text = "배터리 " + battery + "   ·   ● " + (direct ? "다이렉트" : udp ? "UDP" : "릴레이");
                    var span = new Android.Text.SpannableString(text);
                    int dot = text.IndexOf('●');
                    // 점 색: 다이렉트 초록 / UDP 파랑 / 릴레이 주황
                    span.SetSpan(new Android.Text.Style.ForegroundColorSpan(direct ? Android.Graphics.Color.Rgb(76, 175, 80) : udp ? Android.Graphics.Color.Rgb(66, 165, 245) : Android.Graphics.Color.Rgb(255, 167, 38)),
                        dot, dot + 1, Android.Text.SpanTypes.ExclusiveExclusive);
                    statusText.TextFormatted = span;
                }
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


