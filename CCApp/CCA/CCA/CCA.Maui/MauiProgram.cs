using CCA.Droid;
using DependencyHelper;
using DependencyHelper.Droid;

namespace CCA;

public static class MauiProgram
{
    public static MauiApp CreateMauiApp()
    {
        var builder = MauiApp.CreateBuilder().UseMauiApp<App>();
        DependencyService.RegisterSingleton<MethodExt>(new Method_Android());
        builder.ConfigureMauiHandlers(handlers =>
        {
            handlers.AddHandler<CameraPreviewSurface, CameraPreviewHandler>();
            handlers.AddHandler<CameraPlaybackSurface, CameraPlaybackHandler>();
            handlers.AddHandler<AdBannerView, AdBannerViewHandler>();
        });
        return builder.Build();
    }
}
