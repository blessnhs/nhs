using SafeFamily.Network;
using SafeFamily.Views;

namespace SafeFamily;

public sealed class App : Application
{
    private const string ServerHost = "blessnhs.iptime.org";
    private const int ServerPort = 20000;

    private readonly HubClient _hub;
    private readonly FamilyService _family;
    private readonly Window _window;
    private bool _signedIn;

    public App()
    {
        UserAppTheme = AppTheme.Light;
        _hub = new HubClient(ServerHost, ServerPort, MachineId, () => DeviceInfo.Current.Model);
        _family = new FamilyService(_hub);
        _window = new Window(new WaitPage());

        _hub.SignedIn += session => MainThread.BeginInvokeOnMainThread(async () =>
        {
            if (_signedIn)
                await session.SaveAsync();
        });
        _hub.SignedOut += reason => MainThread.BeginInvokeOnMainThread(() => SignOut(reason));
        _hub.StateChanged += _ => MainThread.BeginInvokeOnMainThread(ShowState);
        _family.Changed += () => MainThread.BeginInvokeOnMainThread(ShowState);
        _ = ResumeSessionAsync();
    }

    public static new App Current => (App)Application.Current!;

    public FamilyService Family => _family;
    public HubState HubState => _hub.State;

    protected override Window CreateWindow(IActivationState? activationState) => _window;

    protected override void OnResume() => _hub.Wake();

    public async Task SignInAsync()
    {
        var idToken = await GoogleSignIn.RequestIdTokenAsync();
        if (idToken != null)
            Connect(null, idToken);
    }

    public void SignOut(string? reason = null)
    {
        _signedIn = false;
        _hub.Stop();
        Session.Clear();
        _family.Clear();
        if (reason == null)
            GoogleSignIn.ForgetAccount();
        _window.Page = new LoginPage(reason);
    }

    private async Task ResumeSessionAsync()
    {
        var session = await Session.LoadAsync();
        MainThread.BeginInvokeOnMainThread(() =>
        {
            if (session != null)
                Connect(session, null);
            else
                _window.Page = new LoginPage(null);
        });
    }

    private void Connect(Session? session, string? googleIdToken)
    {
        _signedIn = true;
        _window.Page = new WaitPage();
        _hub.Start(session, googleIdToken);
    }

    // 로그인한 뒤에는 가족 상태에 맞는 화면을 보여 준다.
    private void ShowState()
    {
        if (!_signedIn)
            return;

        if (_family.Current is not { } family)
        {
            if (_window.Page is not WaitPage)
                _window.Page = new WaitPage();
        }
        else if (family.VarMyRole == SAFE_ROLE.None)
        {
            if (_window.Page is not NavigationPage)
                _window.Page = new NavigationPage(new StartPage()) { BarBackgroundColor = Ui.Background, BarTextColor = Ui.Text };
        }
        else
        {
            if (_window.Page is not FamilyPage)
                _window.Page = new FamilyPage();
            ((FamilyPage)_window.Page).Show(family, _hub.State);
        }
    }

    private static string MachineId() =>
        Android.Provider.Settings.Secure.GetString(
            Android.App.Application.Context.ContentResolver, Android.Provider.Settings.Secure.AndroidId) ?? "";
}
