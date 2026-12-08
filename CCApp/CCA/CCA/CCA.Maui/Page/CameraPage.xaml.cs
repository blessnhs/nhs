using CCA.Navigation;

namespace CCA.Page;

public partial class CameraPage : PopupPage
{
    public static long CurrentMaxStreamDurationMs =>
        User.IsPremium || User.MaxStreamMinutes <= 0
            ? 0
            : User.MaxStreamMinutes * 60_000L;

    public delegate void DoSomeDelegate(string parameter, Action<string> callback);
    public DoSomeDelegate OnControl;

    private readonly long openedAtMs = Environment.TickCount64;
    private CancellationTokenSource maxDurationCts;
    private CancellationTokenSource powerSaveCts;
    private int maxDurationClosed;
    private bool powerSaveActive;
    private int burnInShiftStep;
    private static readonly TimeSpan AutoPowerSaveDelay = TimeSpan.FromSeconds(30);

    public bool StandbyMode { get; }

    public CameraPage() : this(standbyMode: false)
    {
    }

    public CameraPage(bool standbyMode)
    {
        StandbyMode = standbyMode;
        InitializeComponent();
        DeviceLabel.Text = standbyMode
            ? $"{DeviceInfo.Model} · 상시 감시 모드"
            : DeviceInfo.Model;
        PreviewHost.Children.Add(new CCA.Droid.CameraPreviewSurface(this));
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        StartMaxDurationWatcher();
        ScheduleAutoPowerSave();
    }

    protected override void OnDisappearing()
    {
        StopMaxDurationWatcher();
        ExitPowerSave(reschedule: false);
        base.OnDisappearing();
    }

    private void ScheduleAutoPowerSave()
    {
        CancelPowerSaveTimer();
        if (powerSaveActive)
            return;

        var cts = new CancellationTokenSource();
        powerSaveCts = cts;
        _ = AutoPowerSaveLoopAsync(cts.Token);
    }

    private void CancelPowerSaveTimer()
    {
        var cts = Interlocked.Exchange(ref powerSaveCts, null);
        if (cts == null)
            return;

        try { cts.Cancel(); } catch { }
        cts.Dispose();
    }

    private async Task AutoPowerSaveLoopAsync(CancellationToken token)
    {
        try
        {
            await Task.Delay(AutoPowerSaveDelay, token);
            if (!token.IsCancellationRequested)
                MainThread.BeginInvokeOnMainThread(EnterPowerSave);
        }
        catch (OperationCanceledException)
        {
        }
    }

    private void EnterPowerSave()
    {
        if (powerSaveActive)
            return;

        CancelPowerSaveTimer();
        powerSaveActive = true;
        PowerSaveOverlay.IsVisible = true;
        SetScreenBrightness(0.01f);

        var cts = new CancellationTokenSource();
        powerSaveCts = cts;
        _ = ShiftBurnInHintAsync(cts.Token);
    }

    private void ExitPowerSave(bool reschedule)
    {
        CancelPowerSaveTimer();
        if (powerSaveActive)
        {
            powerSaveActive = false;
            PowerSaveOverlay.IsVisible = false;
            PowerSaveHintBox.TranslationX = 0;
            PowerSaveHintBox.TranslationY = 0;
            SetScreenBrightness(-1f);
        }
        else if (!reschedule)
        {
            SetScreenBrightness(-1f);
        }

        if (reschedule)
            ScheduleAutoPowerSave();
    }

    private async Task ShiftBurnInHintAsync(CancellationToken token)
    {
        try
        {
            while (!token.IsCancellationRequested && powerSaveActive)
            {
                await Task.Delay(TimeSpan.FromSeconds(60), token);
                if (token.IsCancellationRequested || !powerSaveActive)
                    break;

                burnInShiftStep = (burnInShiftStep + 1) % 6;
                double dx = (burnInShiftStep % 3 - 1) * 32;
                double dy = (burnInShiftStep / 3 == 0 ? -1 : 1) * 48;
                MainThread.BeginInvokeOnMainThread(() =>
                {
                    if (powerSaveActive)
                    {
                        PowerSaveHintBox.TranslationX = dx;
                        PowerSaveHintBox.TranslationY = dy;
                    }
                });
            }
        }
        catch (OperationCanceledException)
        {
        }
    }

    private static void SetScreenBrightness(float brightness)
    {
#if ANDROID
        try
        {
            var window = CCA.Droid.MainActivity.activity?.Window;
            if (window == null)
                return;
            var attrs = window.Attributes;
            if (attrs == null)
                return;
            attrs.ScreenBrightness = brightness;
            window.Attributes = attrs;
        }
        catch
        {
        }
#endif
    }

    private void OnEnterPowerSave(object sender, EventArgs e)
    {
        EnterPowerSave();
    }

    private void OnExitPowerSave(object sender, TappedEventArgs e)
    {
        ExitPowerSave(reschedule: true);
    }

    private void StartMaxDurationWatcher()
    {
        StopMaxDurationWatcher();
        if (StandbyMode || Volatile.Read(ref maxDurationClosed) != 0)
            return;

        if (CurrentMaxStreamDurationMs <= 0)
            return;

        var cts = new CancellationTokenSource();
        maxDurationCts = cts;
        _ = WatchMaxDurationAsync(cts.Token);
    }

    private void StopMaxDurationWatcher()
    {
        var cts = Interlocked.Exchange(ref maxDurationCts, null);
        if (cts == null)
            return;

        try { cts.Cancel(); } catch { }
        cts.Dispose();
    }

    private async Task WatchMaxDurationAsync(CancellationToken token)
    {
        try
        {
            long limitMs = CurrentMaxStreamDurationMs;
            if (limitMs <= 0)
                return;

            long elapsedMs = Environment.TickCount64 - openedAtMs;
            long remainingMs = limitMs - elapsedMs;
            if (remainingMs > 0)
                await Task.Delay(TimeSpan.FromMilliseconds(remainingMs), token);

            if (!token.IsCancellationRequested && CurrentMaxStreamDurationMs > 0)
                TriggerMaxDurationClose();
        }
        catch (OperationCanceledException)
        {
        }
    }

    internal void TriggerMaxDurationClose()
    {
        if (Interlocked.Exchange(ref maxDurationClosed, 1) != 0)
            return;

        StopMaxDurationWatcher();
        _ = CloseByMaxDurationAsync();
    }

    private async Task CloseByMaxDurationAsync()
    {
        lock (NetProcess.TargetPlayerId)
            NetProcess.TargetPlayerId.Clear();

        await PopupNavigation.Instance.RemovePageAsync(this);
    }

    public void ControlCamera(string command)
    {
        OnControl?.Invoke(command, _ => { });
    }

    internal void UpdateStreamStatus(int viewers, int directPeers, int p2pUdpPeers, int udpRelayPeers, int width, int height,
        int bitrate, bool microphoneEnabled, bool alertEnabled, bool nightModeEnabled, bool recordingEventClip, int quality, int battery)
    {
        string tierTag = User.IsPremium ? "HD · 무제한" : $"SD · 최대 {User.MaxStreamMinutes}분";
        string modeTag = StandbyMode ? " · 상시 대기" : "";
        string guardTag = alertEnabled ? " · 감지 ON" : "";
        string recTag = recordingEventClip ? " · ● 이벤트 녹화" : "";
        BroadcastLabel.Text = viewers == 0
            ? $"시청자 대기 중 ({tierTag}{modeTag}{guardTag}{recTag})"
            : $"시청 요청 {viewers}명 ({tierTag}{modeTag}{guardTag}{recTag})";
        BatteryLabel.Text = battery >= 0 ? $"배터리 {battery}%" : "배터리 확인 중";
        VideoLabel.Text = viewers == 0 ? $"미리보기 {width} × {height}" :
            $"영상 {width} × {height}  ·  설정 비트레이트 {bitrate / 1000:N0} kbps";
        int hubRelayPeers = Math.Max(0, viewers - directPeers - p2pUdpPeers - udpRelayPeers);
        RouteLabel.Text = $"직접TCP {directPeers} · P2P {p2pUdpPeers} · UDP중계 {udpRelayPeers} · HUB {hubRelayPeers}";
        MicButton.Text = microphoneEnabled ? "마이크 ON" : "마이크 OFF";
        NightButton.Text = nightModeEnabled ? "야간 ON" : "야간";
        if (nightModeEnabled)
        {
            NightButton.BackgroundColor = Color.FromArgb("#1D4ED8");
            NightButton.TextColor = Colors.White;
        }
        else
        {
            NightButton.ClearValue(Button.BackgroundColorProperty);
            NightButton.ClearValue(Button.TextColorProperty);
        }
        AlertButton.Text = alertEnabled ? "감지 ON" : "감지 OFF";
        if (alertEnabled)
        {
            AlertButton.BackgroundColor = Color.FromArgb("#086653");
            AlertButton.TextColor = Colors.White;
        }
        else
        {
            AlertButton.ClearValue(Button.BackgroundColorProperty);
            AlertButton.ClearValue(Button.TextColorProperty);
        }
        QualityLabel.Text = quality.ToString();
    }

    internal void ShowCameraError()
    {
        BroadcastLabel.Text = "카메라를 시작할 수 없습니다.";
        VideoLabel.Text = "카메라 권한과 다른 앱의 사용 여부를 확인하세요.";
    }

    private void OnCameraControl(object sender, EventArgs e)
    {
        if (!powerSaveActive)
            ScheduleAutoPowerSave();

        if (sender is Button { CommandParameter: string command })
        {
            if (command == "ALERT" && !User.IsPremium)
            {
                DependencyHelper.MethodExt platform = DependencyService.Get<DependencyHelper.MethodExt>();
                platform?.ShowToast("움직임/소리 감지 알림은 프리미엄 전용 기능입니다.");
                _ = PopupNavigation.Instance.PushAsync(new PremiumPage());
                return;
            }
            ControlCamera(command);
        }
    }

    private async void OnClose(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
