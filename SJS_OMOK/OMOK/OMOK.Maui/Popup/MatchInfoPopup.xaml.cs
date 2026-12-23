using OMOK.Navigation;
using OMOK.Network;

namespace OMOK.Popup;

public partial class MatchInfoPopup : PopupPage
{
    private const int FallbackDelaySeconds = 10;
    private readonly GameType _gameType;
    private readonly Action? _onAiFallback;
    private readonly IDispatcherTimer _timer;
    private int _elapsedSeconds = 0;
    private bool _closed = false;

    public MatchInfoPopup(GameType gameType = GameType.GameOmok, Action? onAiFallback = null)
    {
        InitializeComponent();
        _gameType = gameType;
        _onAiFallback = onAiFallback;

        bool isBaduk = gameType == GameType.GameBaduk;
        if (isBaduk)
        {
            CardBorder.Stroke = Color.FromArgb("#F59E0B");
            ModeBadge.BackgroundColor = Color.FromArgb("#78350F");
            ModeBadgeLabel.TextColor = Color.FromArgb("#FEF3C7");
            MatchSpinner.Color = Color.FromArgb("#F59E0B");
        }

        string gradeText = Helper.LevelConverter(User.myInfo.level);
        if (User.Locale != "ko")
        {
            ModeBadgeLabel.Text = isBaduk ? "⚫⚪ Baduk 19x19" : "⚔️ Omok 15x15";
            TitleLabel.Text = isBaduk ? "Baduk 1:1 Match" : "Omok 1:1 Match";
            MyGradeLabel.Text = $"Grade: {gradeText}";
            AiFallbackLabel.Text = "AI match if no opponent";
            CancelBtn.Text = "Cancel";
        }
        else
        {
            ModeBadgeLabel.Text = isBaduk ? "⚫⚪ 19줄 정통 바둑" : "⚔️ 15줄 오목 대전";
            TitleLabel.Text = isBaduk ? "실시간 바둑 1:1 매칭" : "실시간 오목 1:1 매칭";
            MyGradeLabel.Text = $"내 급수: {gradeText}";
        }

        AiFallbackSwitch.IsToggled = OMOK.Baduk.BadukAudio.IsAiMatchFallbackEnabled;
        UpdateDesc();

        _timer = Dispatcher.CreateTimer();
        _timer.Interval = TimeSpan.FromSeconds(1);
        _timer.Tick += async (_, _) =>
        {
            if (_closed)
                return;

            _elapsedSeconds++;
            int m = _elapsedSeconds / 60;
            int s = _elapsedSeconds % 60;
            ElapsedLabel.Text = $"⏱ {m:00}:{s:00}";

            if (OMOK.Baduk.BadukAudio.IsAiMatchFallbackEnabled && _elapsedSeconds >= FallbackDelaySeconds && _onAiFallback != null)
            {
                _closed = true;
                _timer.Stop();
                NetProcess.SendCancelMatchMessage(_gameType);
                await PopupNavigation.Instance.RemovePageAsync(this);
                DependencyService.Get<IMethodExt>()?.ShowToast(
                    User.Locale != "ko" ? "No players available. Starting AI match!" : "대기 중인 상대가 없어 AI와 대국을 시작합니다.");
                _onAiFallback.Invoke();
            }
            else
            {
                UpdateDesc();
            }
        };
        _timer.Start();
    }

    private void UpdateDesc()
    {
        bool fallback = OMOK.Baduk.BadukAudio.IsAiMatchFallbackEnabled;
        if (User.Locale != "ko")
        {
            DescLabel.Text = fallback
                ? $"Searching... (AI match in {Math.Max(0, FallbackDelaySeconds - _elapsedSeconds)}s)"
                : "Waiting for a human opponent...";
        }
        else
        {
            DescLabel.Text = fallback
                ? $"상대를 찾고 있습니다... ({Math.Max(0, FallbackDelaySeconds - _elapsedSeconds)}초 후 AI 매칭)"
                : "실제 유저 상대를 기다리는 중입니다...";
        }
    }

    private void OnAiFallbackToggled(object? sender, ToggledEventArgs e)
    {
        OMOK.Baduk.BadukAudio.IsAiMatchFallbackEnabled = e.Value;
        UpdateDesc();
    }

    protected override void OnDisappearing()
    {
        _closed = true;
        _timer.Stop();
        base.OnDisappearing();
    }

    private async void OnCancelClicked(object? sender, EventArgs e)
    {
        _closed = true;
        _timer.Stop();
        NetProcess.SendCancelMatchMessage(_gameType);
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
