using MauiPage = Microsoft.Maui.Controls.Page;

namespace CCA.Navigation;

public class PopupPage : ContentPage
{
}

public sealed class PopupNavigation
{
    public static PopupNavigation Instance { get; } = new();

    private readonly SemaphoreSlim transition = new(1, 1);

    private static INavigation Navigation =>
        Application.Current?.Windows.FirstOrDefault()?.Page?.Navigation;

    public IReadOnlyList<MauiPage> PopupStack => Navigation?.ModalStack ?? Array.Empty<MauiPage>();

    public Task PushAsync(PopupPage page, bool animate = true) =>
        RunAsync(nav => nav.PushModalAsync(page, animate));

    public Task PopAsync(bool animate = true) =>
        RunAsync(async nav =>
        {
            if (nav.ModalStack.Count != 0)
                await nav.PopModalAsync(animate);
        });

    public Task RemovePageAsync(MauiPage page, Func<bool> canClose = null) =>
        RunAsync(async nav =>
        {
            if (nav.ModalStack.LastOrDefault() == page && (canClose == null || canClose()))
                await nav.PopModalAsync();
        });

    public Task ReplaceTopAsync(MauiPage current, Func<PopupPage> createPage) =>
        RunAsync(async nav =>
        {
            if (nav.ModalStack.LastOrDefault() != current)
                return;

            var next = createPage();
            await nav.PopModalAsync(false);
            await nav.PushModalAsync(next);
        });

    public Task PopAllAsync(bool animate = true) =>
        RunAsync(nav => ClearAsync(nav, animate));

    public Task ReplaceAllAsync(Func<PopupPage> createPage) =>
        RunAsync(async nav =>
        {
            var page = createPage();
            await ClearAsync(nav, false);
            await nav.PushModalAsync(page);
        });

    public Task ShowOnceAsync<TPage>() where TPage : PopupPage, new() =>
        RunAsync(async nav =>
        {
            if (nav.ModalStack.OfType<TPage>().Any())
                return;

            if (nav.ModalStack.Count != 0)
                await nav.PopModalAsync(false);
            await nav.PushModalAsync(new TPage());
        });

    private static async Task ClearAsync(INavigation nav, bool animate)
    {
        while (nav.ModalStack.Count != 0)
            await nav.PopModalAsync(animate);
    }

    private Task RunAsync(Func<INavigation, Task> action) =>
        MainThread.InvokeOnMainThreadAsync(async () =>
        {
            await transition.WaitAsync();
            try
            {
                var nav = Navigation;
                if (nav != null)
                    await action(nav);
            }
            catch (Exception ex)
            {
                System.Diagnostics.Trace.TraceError("CCA popup navigation: {0}", ex);
                ErrorReporter.Report("Navigation", ex);
            }
            finally
            {
                transition.Release();
            }
        });
}
