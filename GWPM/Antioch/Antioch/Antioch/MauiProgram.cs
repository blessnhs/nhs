using Microsoft.Maui;
using Microsoft.Maui.Hosting;

namespace Antioch;

public static class MauiProgram
{
    public static MauiApp CreateMauiApp() => MauiApp.CreateBuilder()
        .UseMauiApp<App>()
#if ANDROID
        .ConfigureMauiHandlers(handlers =>
        {
            handlers.AddHandler<LocalCameraSurface, LocalCameraHandler>();
            handlers.AddHandler<RemoteCameraSurface, RemoteCameraHandler>();
            handlers.AddHandler<BibleScrollView, BibleScrollHandler>();
        })
#endif
        .Build();
}

