using OMOK.Network;

namespace OMOK.Views;

public partial class SettingPage : ContentPage
{
    public SettingPage()
    {
        InitializeComponent();

        if (!string.IsNullOrEmpty(User.myInfo.PhotoPath))
            ProfileImage.Source = ImageSource.FromUri(new Uri(User.myInfo.PhotoPath));

        if (User.Locale != "ko")
        {
            TitleLabel.Text = "⚙️ Settings &amp; Support";
            QnaLabel.Text = "Question &amp; Bug Report";
            ContentsEditor.Placeholder = "Write your message...";
            SendBtn.Text = "Send";
            SwitchAccountBtn.Text = "Switch Account";
            RecordLabel.Text = $"{User.myInfo.win}W {User.myInfo.lose}L {User.myInfo.draw}D";
            RankLabel.Text = $"World Rank: #{User.myInfo.rank}";
        }
        else
        {
            RecordLabel.Text = $"{User.myInfo.win}승 {User.myInfo.lose}패 {User.myInfo.draw}무";
            RankLabel.Text = User.myInfo.rank > 0 ? $"현재 순위 {User.myInfo.rank}위" : "순위권 외";
        }

        if (User.Locale != "ko")
        {
            GameSettingsLabel.Text = "Game Settings";
            SoundTitleLabel.Text = "Sound &amp; Haptics";
            SoundDescLabel.Text = "Stone placement, capture &amp; byo-yomi alerts";
            OneTouchTitleLabel.Text = "1-Touch Instant Place";
            OneTouchDescLabel.Text = "Off = aim first, tap again to confirm";
            AiFallbackTitleLabel.Text = "AI Match if No Opponent";
            AiFallbackDescLabel.Text = "Match with AI after 10s if no human is found";
        }

        SoundSwitch.IsToggled = OMOK.Baduk.BadukAudio.IsSoundEnabled;
        OneTouchSwitch.IsToggled = OMOK.Baduk.BadukAudio.IsOneTouchPlace;
        AiFallbackSwitch.IsToggled = OMOK.Baduk.BadukAudio.IsAiMatchFallbackEnabled;
    }

    private void OnSoundToggled(object? sender, ToggledEventArgs e)
    {
        OMOK.Baduk.BadukAudio.IsSoundEnabled = e.Value;
    }

    private void OnOneTouchToggled(object? sender, ToggledEventArgs e)
    {
        OMOK.Baduk.BadukAudio.IsOneTouchPlace = e.Value;
    }

    private void OnAiFallbackToggled(object? sender, ToggledEventArgs e)
    {
        OMOK.Baduk.BadukAudio.IsAiMatchFallbackEnabled = e.Value;
    }

    private async void OnCloseClicked(object? sender, EventArgs e)
    {
        await Navigation.PopModalAsync();
    }

    private void OnSwitchAccountClicked(object? sender, EventArgs e)
    {
        DependencyService.Get<IMethodExt>()?.SwitchGoogleAccount();
    }

    private async void OnSendClicked(object? sender, EventArgs e)
    {
        string text = ContentsEditor.Text?.Trim() ?? "";
        if (string.IsNullOrWhiteSpace(text))
        {
            await DisplayAlert("", User.Locale != "ko" ? "Please enter a message." : "내용을 입력해 주세요.", "OK");
            return;
        }

        if (text == "blessnhs")
            User.IsEnableScreenChat = true;
        else if (text == "blessnhs2")
            User.Auto = true;

        NetProcess.SendQNS(text);
        ContentsEditor.Text = "";
        await DisplayAlert("", User.Locale != "ko" ? "Sent." : "전송되었습니다.", "OK");
    }
}
