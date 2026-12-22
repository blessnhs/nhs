using OMOK.Navigation;
using OMOK.Network;

namespace OMOK.Popup;

public partial class MyGradePopup : PopupPage
{
    public MyGradePopup()
    {
        InitializeComponent();

        if (User.Locale != "ko")
        {
            TitleLabel.Text = "🎖️ My Grade";
            RuleNoteLabel.Text = "Starts at 19 Kyu · Auto-promotes by total wins (up to 9 Dan)";
            CloseBtn.Text = "Close";
        }

        NetProcess.MyGradeReceived += OnMyGradeReceived;
        ApplyStats(User.myInfo.level, User.myInfo.win, User.myInfo.lose, User.myInfo.draw);

        if (User.IsLogin)
            NetProcess.SendMyGrade();
    }

    protected override void OnDisappearing()
    {
        base.OnDisappearing();
        NetProcess.MyGradeReceived -= OnMyGradeReceived;
    }

    private void OnMyGradeReceived(MY_GRADE_RES res)
    {
        if (res.VarCode != ErrorCode.Success)
            return;

        User.myInfo.level = res.VarLevel;
        User.myInfo.win = res.VarWin;
        User.myInfo.lose = res.VarLose;
        User.myInfo.draw = res.VarDraw;
        User.myInfo.score = res.VarScore;
        User.myInfo.rank = res.VarRank;
        User.NotifySessionUpdated();

        ApplyStats(res.VarLevel, res.VarWin, res.VarLose, res.VarDraw);
    }

    private void ApplyStats(int rawLevel, int win, int lose, int draw)
    {
        int level = Helper.CalcLevelFromWins(win);
        if (rawLevel > level) level = rawLevel;

        GradeBadgeLabel.Text = Helper.LevelConverter(level);
        RecordSummaryLabel.Text = User.Locale != "ko"
            ? $"{win}W · {lose}L · {draw}D"
            : $"{win}승 {lose}패 {draw}무";

        if (level >= Helper.MaxLevel)
        {
            NextGradeLabel.Text = User.Locale != "ko" ? "Max Grade Reached (9 Dan)!" : "최고 등급(9단) 달성!";
            PromoProgress.Progress = 1.0;
            return;
        }

        int curReq = Helper.WinsRequiredForLevel(level);
        int nextReq = Helper.WinsRequiredForLevel(level + 1);
        int remain = Math.Max(0, nextReq - win);
        int span = Math.Max(1, nextReq - curReq);
        double pct = Math.Clamp((win - curReq) / (double)span, 0.0, 1.0);

        PromoProgress.Progress = pct;
        string nextGradeName = Helper.LevelConverter(level + 1);
        NextGradeLabel.Text = User.Locale != "ko"
            ? $"{remain} more win(s) to {nextGradeName}"
            : $"다음 {nextGradeName} 승급까지 {remain}승 남음 ({win}/{nextReq}승)";
    }

    private async void OnCloseClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
