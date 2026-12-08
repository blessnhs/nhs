using CCA.Page;
using FullCameraApp.Droid;
using Microsoft.Maui.Handlers;

namespace CCA.Droid;

public sealed class CameraPreviewSurface(CameraPage owner) : View
{
    public CameraPage Owner { get; } = owner;
}

public sealed class CameraPlaybackSurface(CameraViewer owner) : View
{
    public CameraViewer Owner { get; } = owner;

    public void RotateBy(int degrees)
    {
        if (Handler?.PlatformView is CameraViewerRenderer renderer)
            renderer.RotateBy(degrees);
    }

    public bool IsRecording => Handler?.PlatformView is CameraViewerRenderer renderer && renderer.IsRecording;

    public float ZoomScale => Handler?.PlatformView is CameraViewerRenderer renderer ? renderer.ZoomScale : 1.0f;

    public DateTime? RecordingStartedAtUtc =>
        Handler?.PlatformView is CameraViewerRenderer renderer ? renderer.RecordingStartedAtUtc : null;

    public bool StartRecording(out string error)
    {
        if (Handler?.PlatformView is CameraViewerRenderer renderer)
            return renderer.StartRecording(out error);
        error = "영상 화면이 준비되지 않았습니다.";
        return false;
    }

    public RecordingResult StopRecording()
    {
        return Handler?.PlatformView is CameraViewerRenderer renderer ? renderer.StopRecording() : null;
    }
}

public sealed class CameraPreviewHandler() : ViewHandler<CameraPreviewSurface, CameraPageRenderer>(ViewMapper)
{
    protected override CameraPageRenderer CreatePlatformView() => new(Context, VirtualView.Owner);

    protected override void DisconnectHandler(CameraPageRenderer platformView)
    {
        platformView.DisconnectPage();
        base.DisconnectHandler(platformView);
    }
}

public sealed class CameraPlaybackHandler() : ViewHandler<CameraPlaybackSurface, CameraViewerRenderer>(ViewMapper)
{
    protected override CameraViewerRenderer CreatePlatformView() => new(Context, VirtualView.Owner);

    protected override void DisconnectHandler(CameraViewerRenderer platformView)
    {
        platformView.StopPlayback();
        base.DisconnectHandler(platformView);
    }
}
