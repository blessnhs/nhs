using CCA.Page;
using Microsoft.Maui.Controls.Compatibility.Hosting;
using FullCameraApp.Droid;

namespace CCA;

public static class MauiProgram
{
    public static MauiApp CreateMauiApp()
    {
        var builder = MauiApp.CreateBuilder().UseMauiApp<App>().UseMauiCompatibility();
        builder.ConfigureMauiHandlers(handlers =>
        {
            handlers.AddCompatibilityRenderer(typeof(CameraPage), typeof(CameraPageRenderer));
            handlers.AddCompatibilityRenderer(typeof(CameraViewer), typeof(CameraViewerRenderer));
        });
        return builder.Build();
    }
}
