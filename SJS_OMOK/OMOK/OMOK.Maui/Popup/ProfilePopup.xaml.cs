using OMOK.Navigation;

namespace OMOK.Popup;

public partial class ProfilePopup : PopupPage
{
    public ProfilePopup()
    {
        InitializeComponent();
        LoadProfile();
    }

    private void LoadProfile()
    {
        if (!string.IsNullOrEmpty(User.myInfo.PhotoPath))
            AvatarImage.Source = ImageSource.FromUri(new Uri(User.myInfo.PhotoPath));

        string lv = Helper.LevelConverter(User.myInfo.level);
        string name = string.IsNullOrWhiteSpace(User.myInfo.NickName) ? "Guest" : User.myInfo.NickName;
        NameLevelLabel.Text = $"{name} · {lv}";
        EmailLabel.Text = !User.IsGuest ? User.EMail : User.Locale != "ko" ? "Guest account" : "게스트 계정";

        if (User.Locale != "ko")
        {
            RecordLabel.Text = $"Record: {User.myInfo.win}W {User.myInfo.lose}L {User.myInfo.draw}D";
            RankLabel.Text = $"World Rank: #{User.myInfo.rank}";
            ScoreLabel.Text = $"Promotion Points: {User.myInfo.score} / 100";
            SwitchAccountBtn.Text = "Switch Account";
            CloseBtn.Text = "Close";
        }
        else
        {
            RecordLabel.Text = $"전적: {User.myInfo.win}승 {User.myInfo.lose}패 {User.myInfo.draw}무";
            RankLabel.Text = User.myInfo.rank > 0 ? $"월드 랭킹: {User.myInfo.rank}위" : "월드 랭킹: 순위권 외";
            ScoreLabel.Text = $"승급 포인트: {User.myInfo.score} / 100";
        }

        ScoreProgress.Progress = Math.Clamp(User.myInfo.score / 100.0, 0.0, 1.0);
    }

    private async void OnSwitchAccountClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
        DependencyService.Get<IMethodExt>()?.SwitchAccount();
    }

    private async void OnCloseClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
