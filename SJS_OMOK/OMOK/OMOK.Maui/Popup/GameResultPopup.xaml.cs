using OMOK.Navigation;

namespace OMOK.Popup;

public partial class GameResultPopup : PopupPage
{
    private readonly Action? _onConfirmed;

    public GameResultPopup(GAME_RESULT_NTY nty, Action? onConfirmed = null, bool showFinalBoard = false)
    {
        InitializeComponent();
        _onConfirmed = onConfirmed;

        bool iWon = nty.VarIndex == User.Id;
        if (iWon)
        {
            ResultTitle.Text = User.Locale == "ko" ? "🏆 승리!" : "🏆 Victory!";
            ResultTitle.TextColor = Color.FromArgb("#F59E0B");
            CardBorder.Stroke = Color.FromArgb("#F59E0B");
        }
        else
        {
            ResultTitle.Text = User.Locale == "ko" ? "패배" : "Defeat";
            ResultTitle.TextColor = Color.FromArgb("#F43F5E");
            CardBorder.Stroke = Color.FromArgb("#F43F5E");
        }

        WinnerLabel.Text = User.Locale == "ko"
            ? $"승자: {nty.VarName}"
            : $"Winner: {nty.VarName}";

        int prevLv = User.myInfo.level;
        int myLv = iWon ? nty.VarLevel2 : nty.VarLevel1;
        int myPt = iWon ? nty.VarLevelPoint2 : nty.VarLevelPoint1;
        User.myInfo.level = myLv;
        User.myInfo.score = myPt;

        if (iWon && myLv > prevLv)
        {
            PromotionBanner.IsVisible = true;
            PromotionLabel.Text = User.Locale == "ko"
                ? $"🎉 승급 축하! {Helper.LevelConverter(prevLv)} → {Helper.LevelConverter(myLv)}"
                : $"🎉 Promoted! {Helper.LevelConverter(prevLv)} → {Helper.LevelConverter(myLv)}";
        }

        LevelInfoLabel.Text = User.Locale == "ko"
            ? $"현재 등급: {Helper.LevelConverter(myLv)} ({myPt}점)"
            : $"Rank: {Helper.LevelConverter(myLv)} ({myPt} pts)";
        OkBtn.Text = showFinalBoard
            ? (User.Locale == "ko" ? "최종 바둑판 보기" : "View final board")
            : (User.Locale == "ko" ? "로비로 돌아가기" : "Back to Lobby");
    }

    private async void OnOkClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
        _onConfirmed?.Invoke();
    }
}
