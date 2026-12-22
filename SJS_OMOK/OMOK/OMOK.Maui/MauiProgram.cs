using OMOK.Droid;

namespace OMOK;

public static class MauiProgram
{
    public static MauiApp CreateMauiApp()
    {
        var builder = MauiApp.CreateBuilder().UseMauiApp<App>();
        DependencyService.RegisterSingleton<IMethodExt>(new Method_Android());
        return builder.Build();
    }
}
