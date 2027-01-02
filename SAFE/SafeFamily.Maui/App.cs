using SafeFamily.Network;
using SafeFamily.Views;

namespace SafeFamily;

/// <summary>로그인, 연결, 위치 공유 상태. 자녀 폰에서는 화면 없이 위치 서비스만 떠 있을 때도 살아 있다.</summary>
public sealed class App : Application
{
    private const string ServerHost = "blessnhs.iptime.org";
    private const int ServerPort = 20000;
    private const string SharingKey = "share_location";

    private enum Step { Starting, SignedOut, SignedIn }

    private readonly HubClient _hub;
    private readonly FamilyService _family;
    private readonly LocationReporter _reporter;
    private Window? _window;
    private bool _visible;
    private Step _step = Step.Starting;
    private string? _signOutReason;

    public App()
    {
        UserAppTheme = AppTheme.Light;
        Alerts.CreateChannels();
        _hub = new HubClient(ServerHost, ServerPort, MachineId, () => DeviceInfo.Current.Model);
        _family = new FamilyService(_hub);
        _reporter = new LocationReporter(_hub, Android.OS.SystemClock.ElapsedRealtime);

        _hub.SignedIn += session => MainThread.BeginInvokeOnMainThread(async () =>
        {
            if (_step == Step.SignedIn)
                await session.SaveAsync();
        });
        _hub.SignedOut += reason => MainThread.BeginInvokeOnMainThread(() => SignOut(reason));
        _hub.StateChanged += state =>
        {
            if (state == HubState.Ready)
                RegisterPush();
            MainThread.BeginInvokeOnMainThread(ShowState);
        };
        _family.AlertReceived += alert => Alerts.Show(alert.VarKind == SAFE_ALERT_KIND.SafeAlertSos, alert.VarTitle, alert.VarBody, alert.VarTag);
        _family.Changed += () => MainThread.BeginInvokeOnMainThread(() =>
        {
            // 내보내졌거나 다른 가족에 보호자로 들어간 경우
            if (_family.Current is { } family && family.VarMyRole != SAFE_ROLE.Child)
                TurnOffSharing();
            ShowState();
        });
        _reporter.Refused += () => MainThread.BeginInvokeOnMainThread(() =>
        {
            TurnOffSharing();
            ShowState();
        });
        _ = ResumeSessionAsync();
    }

    public static new App Current => (App)Application.Current!;

    public FamilyService Family => _family;
    public LocationReporter Reporter => _reporter;
    public HubState HubState => _hub.State;

    /// <summary>자녀가 위치 공유를 켰는지. 폰을 다시 켜도 유지된다.</summary>
    public bool SharingEnabled => Preferences.Default.Get(SharingKey, false);

    protected override Window CreateWindow(IActivationState? activationState)
    {
        // 위치 서비스 때문에 앱이 살아 있으면 화면만 없어졌다 다시 생길 수 있으므로 창은 매번 새로 만든다.
        var window = new Window(new WaitPage());
        window.Destroying += (_, _) =>
        {
            if (_window == window)
                _window = null;
        };
        window.Resumed += (_, _) => OnVisible();
        window.Stopped += (_, _) => _visible = false;
        _window = window;
        OnVisible();
        return window;
    }

    public async Task SignInAsync()
    {
        var idToken = await GoogleSignIn.RequestIdTokenAsync();
        if (idToken != null)
            Connect(null, idToken);
    }

    /// <summary>구글 계정 없이 이 폰의 게스트 계정으로 로그인한다. 같은 폰이면 전에 쓰던 게스트 계정이 이어진다.</summary>
    public Task SignInAsGuestAsync()
    {
        Connect(null, GuestDevice.LoginToken);
        return Task.CompletedTask;
    }

    public void SignOut(string? reason = null)
    {
        _step = Step.SignedOut;
        _signOutReason = reason;
        TurnOffSharing();
        _hub.Stop();
        Session.Clear();
        _family.Clear();
        Alerts.ForgetPushToken();
        if (reason == null)
            GoogleSignIn.ForgetAccount();
        ShowState();
    }

    /// <summary>위치 공유를 켠다. 권한은 먼저 받아 두어야 한다.</summary>
    public bool StartSharing()
    {
        Preferences.Default.Set(SharingKey, true);
        bool started = LocationService.TryStart(Android.App.Application.Context, appVisible: true);
        ShowState();
        return started;
    }

    /// <summary>자녀가 직접 위치 공유를 멈춘다. 서버에 알려질 때까지 잠깐 기다린다.</summary>
    /// <returns>서버에 알렸으면 true. 연결이 없으면 false 이고, 다시 연결되면 알린다.</returns>
    public async Task<bool> StopSharingAsync()
    {
        if (!SharingEnabled)
            return true;
        TurnOffSharing();
        ShowState();
        try
        {
            await _reporter.ReportOffAsync().WaitAsync(TimeSpan.FromSeconds(5));
            return true;
        }
        catch (TimeoutException)
        {
            return false;
        }
    }

    /// <summary>권한이 꺼지는 등 공유를 이어 갈 수 없게 됨. 켜 둔 설정은 그대로 두고 보호자에게 알린다.</summary>
    public void OnSharingInterrupted()
    {
        _ = _reporter.ReportOffAsync();
        ShowState();
    }

    /// <summary>모든 보호자에게 SOS 를 보낸다. 위치는 찾는 데 시간이 걸리므로 SOS 를 먼저 보내고 이어서 보낸다.</summary>
    /// <exception cref="IOException">20초 동안 다시 시도해도 보내지 못함</exception>
    public async Task<SAFE_RESULT> SendSosAsync()
    {
        long giveUpAt = Environment.TickCount64 + 20_000;
        while (true)
        {
            try
            {
                var result = await _family.SendSosAsync();
                if (result == SAFE_RESULT.SafeOk)
                    _ = ReportSosPlaceAsync();
                return result;
            }
            catch (IOException) when (Environment.TickCount64 < giveUpAt)
            {
                _hub.Wake();
                await Task.Delay(1000);
            }
        }
    }

    private async Task ReportSosPlaceAsync()
    {
        if (await LocationService.LocateNowAsync(Android.App.Application.Context) is { } location)
            await _reporter.ReportAsync(location.Latitude, location.Longitude, location.HasAccuracy ? location.Accuracy : 0,
                location.ElapsedRealtimeNanos / 1_000_000, SharingEnabled);
    }

    /// <summary>이 폰의 푸시 토큰을 HUB 에 알린다. 접속할 때마다, 그리고 토큰이 바뀌었을 때 부른다.</summary>
    public async void RegisterPush()
    {
        try
        {
            if (_hub.State == HubState.Ready && await Alerts.GetPushTokenAsync() is { } token)
                await _family.RegisterPushTokenAsync(token);
        }
        catch (IOException)
        {
            // 연결이 끊김. 다시 접속되면 보낸다.
        }
        MainThread.BeginInvokeOnMainThread(ShowState);
    }

    private void TurnOffSharing()
    {
        _reporter.Clear();
        Preferences.Default.Remove(SharingKey);
        LocationService.Stop(Android.App.Application.Context);
    }

    private void OnVisible()
    {
        _visible = true;
        _hub.Wake();
        _family.RefreshSoon();
        if (SharingEnabled && !LocationService.IsRunning && !LocationService.TryStart(Android.App.Application.Context, appVisible: true))
            OnSharingInterrupted();
        else
            ShowState();
    }

    private async Task ResumeSessionAsync()
    {
        var session = await Session.LoadAsync();
        MainThread.BeginInvokeOnMainThread(() =>
        {
            if (session != null)
            {
                Connect(session, null);
                return;
            }
            _step = Step.SignedOut;
            TurnOffSharing();
            ShowState();
        });
    }

    private void Connect(Session? session, string? loginToken)
    {
        _step = Step.SignedIn;
        _hub.Start(session, loginToken);
        ShowState();
    }

    // 지금 상태에 맞는 화면을 보여 준다. 화면이 보이지 않으면 그리지 않고, 다시 보일 때 그린다.
    public void ShowState()
    {
        if (!_visible || _window is not { } window)
            return;

        if (_step == Step.SignedOut)
        {
            if (window.Page is not LoginPage)
                window.Page = new LoginPage(_signOutReason);
        }
        else if (_step == Step.Starting || _family.Current is not { } family)
        {
            if (window.Page is not WaitPage)
                window.Page = new WaitPage();
        }
        else if (family.VarMyRole == SAFE_ROLE.None)
        {
            if (window.Page is not NavigationPage)
                window.Page = new NavigationPage(new StartPage()) { BarBackgroundColor = Ui.Background, BarTextColor = Ui.Text };
        }
        else
        {
            if (window.Page is not FamilyPage)
                window.Page = new FamilyPage();
            ((FamilyPage)window.Page).Show(family, _hub.State);
        }
    }

    private static string MachineId() =>
        Android.Provider.Settings.Secure.GetString(
            Android.App.Application.Context.ContentResolver, Android.Provider.Settings.Secure.AndroidId) ?? "";
}
