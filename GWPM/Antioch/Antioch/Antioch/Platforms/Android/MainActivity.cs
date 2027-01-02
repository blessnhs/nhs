using Android.App;
using Android.Content.PM;
using Android.OS;

namespace Antioch;

[Activity(Theme = "@style/Maui.SplashTheme", MainLauncher = true, LaunchMode = LaunchMode.SingleTop, ConfigurationChanges = ConfigChanges.ScreenSize | ConfigChanges.Orientation | ConfigChanges.UiMode | ConfigChanges.ScreenLayout | ConfigChanges.SmallestScreenSize | ConfigChanges.Density)]
public class MainActivity : MauiAppCompatActivity
{
    protected override void OnCreate(Bundle savedInstanceState)
    {
        base.OnCreate(savedInstanceState);
        Window?.AddFlags(Android.Views.WindowManagerFlags.KeepScreenOn);

        if (Build.VERSION.SdkInt >= BuildVersionCodes.O)
        {
            var manager = (NotificationManager)GetSystemService(NotificationService);
            manager.CreateNotificationChannel(new NotificationChannel("DE", "Antioch", NotificationImportance.Default));
        }
    }

    private static bool startupSignInAttempted;
    private readonly System.Threading.CancellationTokenSource signInLifetime = new();

    public override void OnWindowFocusChanged(bool hasFocus)
    {
        base.OnWindowFocusChanged(hasFocus);
        if (hasFocus)
            TryStartupSignIn();
    }

    internal async void TryStartupSignIn()
    {
        if (startupSignInAttempted || User.LoginSuccess || !HasWindowFocus || IsFinishing || IsDestroyed)
            return;

        var windows = Microsoft.Maui.Controls.Application.Current?.Windows;
        if (windows == null || windows.Count == 0 || windows[0].Page is not MainPage page)
            return;

        startupSignInAttempted = true;
        // 처음에만 묻고, 다음부터는 마지막에 고른 방법으로 로그인한다.
        var method = Antioch.View.SettingView.LastLoginMethod;
        if (string.IsNullOrEmpty(method))
            method = await page.setting.AskLoginMethodAsync();
        if (IsFinishing || IsDestroyed || string.IsNullOrEmpty(method))
            return;
        if (method == GuestDevice.Uid)
        {
            page.setting.SignInAsGuest();
            return;
        }

        bool needsAttention = await page.setting.SignInWithGoogleAsync(signInLifetime.Token);
        if (needsAttention && !IsFinishing && !IsDestroyed && ReferenceEquals(page.CurrentView(), page.lobby))
            page.LoadSetting();
    }

    protected override void OnDestroy()
    {
        signInLifetime.Cancel();
        signInLifetime.Dispose();
        base.OnDestroy();
    }

    protected override void OnStop()
    {
        RoomCallPage.CloseActiveCall();
        base.OnStop();
    }
}
