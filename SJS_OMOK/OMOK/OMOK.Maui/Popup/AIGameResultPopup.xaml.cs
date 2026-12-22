using OMOK.Navigation;

namespace OMOK.Popup;

public partial class AIGameResultPopup : PopupPage
{
    public AIGameResultPopup(bool isWin)
    {
        InitializeComponent();
        if (isWin)
        {
            ResultLabel.Text = User.Locale == "ko" ? "🏆 AI 승리!" : "🏆 You Win!";
            ResultLabel.TextColor = Color.FromArgb("#F59E0B");
            CardBorder.Stroke = Color.FromArgb("#F59E0B");
            SubLabel.Text = User.Locale == "ko" ? "축하합니다! 오목을 완성했습니다." : "Congratulations! Five in a row.";
        }
        else
        {
            ResultLabel.Text = User.Locale == "ko" ? "AI에게 패배" : "AI Wins";
            ResultLabel.TextColor = Color.FromArgb("#F43F5E");
            CardBorder.Stroke = Color.FromArgb("#F43F5E");
            SubLabel.Text = User.Locale == "ko" ? "다시 도전해 보세요!" : "Better luck next time!";
        }
        OkBtn.Text = User.Locale == "ko" ? "확인" : "OK";
    }

    private async void OnOkClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
