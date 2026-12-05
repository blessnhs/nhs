using Android.Content;
using Android.Views;
using Android.Widget;
using CCA.Page;
using CCA.Droid;
using DependencyHelper.Droid;

namespace FullCameraApp.Droid
{


    public class CameraViewerRenderer : FrameLayout, TextureView.ISurfaceTextureListener
    {
        public CameraViewerRenderer(Context context, CameraViewer owner) : base(context)
        {
            page = owner;
            SetupUserInterface();
            SetUpPlayTask();
            player.FormatChanged += (w, h, r) => MainThread.BeginInvokeOnMainThread(UpdateVideoTransform);
            player.RecordingStoppedUnexpectedly += result => MainThread.BeginInvokeOnMainThread(() => page.OnRecordingEndedUnexpectedly(result));
        }

        // H.264 + AAC 재생
        AvStreamPlayer player = new AvStreamPlayer();
        TextureView videoView;
        Android.Views.Surface videoSurface;

        protected override void OnDetachedFromWindow()
        {
            StopPlayback();
            base.OnDetachedFromWindow();
        }

        private readonly CameraViewer page;
        private volatile bool isDestroy;
        private int rotation;
        private int timerGeneration;

        private void SetupUserInterface()
        {
            SetBackgroundColor(Android.Graphics.Color.Black);
            KeepScreenOn = true;
            videoView = new TextureView(Context) { SurfaceTextureListener = this };
            AddView(videoView, new FrameLayout.LayoutParams(LayoutParams.MatchParent, LayoutParams.MatchParent));
        }

        internal void RotateBy(int degrees)
        {
            rotation = (rotation + degrees) % 360;
            UpdateVideoTransform();
        }

        internal bool IsRecording => player.IsRecording;
        internal DateTime? RecordingStartedAtUtc => player.RecordingStartedAtUtc;

        internal bool StartRecording(out string error)
        {
            return player.StartRecording(Context, rotation, out error);
        }

        internal RecordingResult StopRecording()
        {
            return player.StopRecording();
        }

        private void SetUpPlayTask()
        {
            int generation = ++timerGeneration;
            page.Dispatcher.StartTimer(TimeSpan.FromSeconds(1), () =>
            {
                if (isDestroy || generation != timerGeneration)
                    return false;

                int width = player.VideoWidth;
                int height = player.VideoHeight;
                page.UpdatePlaybackStatus(width > 0 && height > 0, width, height);
                return true;
            });
        }

        // ---------------- H.264 + AAC (AvStreamPlayer) ----------------
        public void OnSurfaceTextureAvailable(Android.Graphics.SurfaceTexture surfaceTexture, int width, int height)
        {
            try
            {
                if (isDestroy)
                {
                    isDestroy = false;
                    SetUpPlayTask();
                }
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
            StopPlayback();
            return true;
        }

        public void StopPlayback()
        {
            isDestroy = true;
            timerGeneration++;
            player.Stop();
            videoSurface?.Dispose();
            videoSurface = null;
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

            int rot = ((player.VideoRotation + rotation) % 360 + 360) % 360;
            float w = player.VideoWidth, h = player.VideoHeight;
            bool swap = rot == 90 || rot == 270;
            float scale = swap ? Math.Min(vw / h, vh / w) : Math.Min(vw / w, vh / h);

            using var m = new Android.Graphics.Matrix();
            m.SetScale(w * scale / vw, h * scale / vh, vw / 2, vh / 2);
            m.PostRotate(rot, vw / 2, vh / 2);
            videoView.SetTransform(m);
        }
    }

}
