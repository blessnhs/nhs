using System.Collections.Concurrent;
using System.Collections.Generic;
using Android.Content;
using Android.Graphics;
using Android.Views;
using Microsoft.Maui.Handlers;
using MauiView = Microsoft.Maui.Controls.View;

namespace Antioch;

public sealed class LocalCameraSurface(
    Action<IList<AV_SAMPLE>, int, int, int> send,
    Func<int> viewerCount, Action showError,
    Action<int, int, int, int, bool> reportStatus) : MauiView
{
    internal Action<byte[], int> AudioPcm { get; set; }
    internal bool Active { get; private set; }
    private volatile bool videoEnabled = true;
    internal bool VideoEnabled => videoEnabled;
    internal event Action CameraOrViewersChanged;

    internal void ToggleVideo()
    {
        videoEnabled = !videoEnabled;
        Opacity = videoEnabled ? 1 : 0;
        CameraOrViewersChanged?.Invoke();
    }

    internal void UpdateViewers() => CameraOrViewersChanged?.Invoke();
    internal Action<IList<AV_SAMPLE>, int, int, int> Send { get; } = send;
    internal Func<int> ViewerCount { get; } = viewerCount;
    internal Action ShowCameraError { get; } = showError;
    internal Action<int, int, int, int, bool> ReportStatus { get; } = reportStatus;

    internal event Action<bool> EnabledChanged;
    internal event Action KeyFrameRequested;
    internal event Action<string, Action<string>> OnControl;

    internal void Control(string command) => OnControl?.Invoke(command, null);
    internal void RequestKeyFrame() => KeyFrameRequested?.Invoke();

    internal void Activate()
    {
        Active = true;
        EnabledChanged?.Invoke(true);
    }

    internal void Deactivate()
    {
        Active = false;
        EnabledChanged?.Invoke(false);
    }
}

public sealed class RemoteCameraSurface(ConcurrentQueue<AV_FRAME_RES> frames) : MauiView
{
    internal ConcurrentQueue<AV_FRAME_RES> Frames { get; } = frames;
    internal Action<byte[], int> AudioPcm { get; set; }
}

public sealed class LocalCameraHandler() : ViewHandler<LocalCameraSurface, VideoCaptureView>(ViewMapper)
{
    protected override VideoCaptureView CreatePlatformView() => new(Context, VirtualView);

    protected override void DisconnectHandler(VideoCaptureView platformView)
    {
        platformView.DisconnectPage();
        base.DisconnectHandler(platformView);
    }
}

public sealed class RemoteCameraHandler() : ViewHandler<RemoteCameraSurface, VideoPlaybackView>(ViewMapper)
{
    protected override VideoPlaybackView CreatePlatformView() => new(Context, VirtualView.Frames, VirtualView.AudioPcm);

    protected override void DisconnectHandler(VideoPlaybackView platformView)
    {
        platformView.Stop();
        base.DisconnectHandler(platformView);
    }
}

public sealed class VideoPlaybackView : TextureView, TextureView.ISurfaceTextureListener
{
    private readonly AvStreamPlayer player;
    private Surface surface;
    private bool closed;

    public VideoPlaybackView(Context context, ConcurrentQueue<AV_FRAME_RES> frames, Action<byte[], int> audioPcm) : base(context)
    {
        player = new AvStreamPlayer(frames) { AudioPcm = audioPcm };
        player.FormatChanged += (_, _, _) => MainThread.BeginInvokeOnMainThread(UpdateTransform);
        SurfaceTextureListener = this;
    }

    public void OnSurfaceTextureAvailable(SurfaceTexture texture, int width, int height)
    {
        if (closed)
            return;
        surface = new Surface(texture);
        player.Start(surface);
    }

    public bool OnSurfaceTextureDestroyed(SurfaceTexture texture)
    {
        ReleaseSurface();
        return true;
    }

    public void OnSurfaceTextureSizeChanged(SurfaceTexture texture, int width, int height) => UpdateTransform();
    public void OnSurfaceTextureUpdated(SurfaceTexture texture) { }

    private void ReleaseSurface()
    {
        player.Stop();
        surface?.Release();
        surface?.Dispose();
        surface = null;
    }

    internal void Stop()
    {
        closed = true;
        ReleaseSurface();
        SurfaceTextureListener = null;
    }

    private void UpdateTransform()
    {
        float width = Width, height = Height;
        float videoWidth = player.VideoWidth, videoHeight = player.VideoHeight;
        if (closed || width <= 0 || height <= 0 || videoWidth <= 0 || videoHeight <= 0)
            return;

        int rotation = ((player.VideoRotation % 360) + 360) % 360;
        bool rotate = rotation is 90 or 270;
        float scale = rotate ? Math.Min(width / videoHeight, height / videoWidth)
            : Math.Min(width / videoWidth, height / videoHeight);
        using var matrix = new Matrix();
        matrix.SetScale(videoWidth * scale / width, videoHeight * scale / height, width / 2, height / 2);
        matrix.PostRotate(rotation, width / 2, height / 2);
        SetTransform(matrix);
    }
}
