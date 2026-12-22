using OMOK.Navigation;
using OMOK.Network;

namespace OMOK.Popup;

public partial class MatchInfoPopup : PopupPage
{
    private readonly GameType _gameType;
    private readonly IDispatcherTimer _timer;
    private int _elapsedSeconds = 0;

    public MatchInfoPopup(GameType gameType = GameType.GameOmok)
    {
        InitializeComponent();
        _gameType = gameType;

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
            DescLabel.Text = "Searching for an opponent...";
            MyGradeLabel.Text = $"Grade: {gradeText}";
            CancelBtn.Text = "Cancel";
        }
        else
        {
            ModeBadgeLabel.Text = isBaduk ? "⚫⚪ 19줄 정통 바둑" : "⚔️ 15줄 오목 대전";
            TitleLabel.Text = isBaduk ? "실시간 바둑 1:1 매칭" : "실시간 오목 1:1 매칭";
            MyGradeLabel.Text = $"내 급수: {gradeText}";
        }

        _timer = Dispatcher.CreateTimer();
        _timer.Interval = TimeSpan.FromSeconds(1);
        _timer.Tick += (_, _) =>
        {
            _elapsedSeconds++;
            int m = _elapsedSeconds / 60;
            int s = _elapsedSeconds % 60;
            ElapsedLabel.Text = $"⏱ {m:00}:{s:00}";
        };
        _timer.Start();
    }

    private async void OnCancelClicked(object? sender, EventArgs e)
    {
        _timer.Stop();
        NetProcess.SendCancelMatchMessage(_gameType);
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
