using OMOK.Navigation;
using OMOK.Network;

namespace OMOK.Popup;

public partial class NickNameEditPopup : PopupPage
{
    public NickNameEditPopup()
    {
        InitializeComponent();
        if (User.Locale != "ko")
        {
            TitleLabel.Text = "Set Nickname";
            NickNameLabel.Text = "Enter nickname (2-15 chars, no spaces)";
            UsernameEntry.Placeholder = "Nickname";
            ConfirmBtn.Text = "Confirm";
        }

        NetProcess.NickNameChecked += OnNickNameChecked;
    }

    protected override void OnDisappearing()
    {
        base.OnDisappearing();
        NetProcess.NickNameChecked -= OnNickNameChecked;
    }

    private async void OnNickNameChecked(CHECK_NICKNAME_RES res)
    {
        if (res.VarCode == ErrorCode.Success)
        {
            User.myInfo.NickName = res.VarName;
            User.SaveSession();
            User.NotifySessionUpdated();
            await PopupNavigation.Instance.RemovePageAsync(this);
        }
        else
        {
            NickNameLabel.Text = User.Locale != "ko"
                ? "Nickname already exists. Try another."
                : "이미 사용 중인 닉네임입니다.";
            NickNameLabel.TextColor = Color.FromArgb("#F43F5E");
            UsernameEntry.Text = "";
        }
    }

    private void OnConfirmClicked(object? sender, EventArgs e)
    {
        string nick = UsernameEntry.Text?.Trim() ?? "";
        if (nick.Length < 2 || nick.Length > 15 || nick.Contains(' '))
        {
            NickNameLabel.Text = User.Locale != "ko"
                ? "Use 2-15 characters without spaces."
                : "공백 없이 2~15자로 입력하세요.";
            NickNameLabel.TextColor = Color.FromArgb("#F43F5E");
            return;
        }

        NetProcess.SendCheckNickName(nick);
    }
}
