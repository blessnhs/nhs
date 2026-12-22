using OMOK.Navigation;
using OMOK.Network;

namespace OMOK.Popup;

public partial class MatchInfoPopup : PopupPage
{
    private readonly GameType _gameType;

    public MatchInfoPopup(GameType gameType = GameType.GameOmok)
    {
        InitializeComponent();
        _gameType = gameType;

        if (User.Locale != "ko")
        {
            TitleLabel.Text = gameType == GameType.GameBaduk ? "Baduk 1:1 Match" : "Omok 1:1 Match";
            DescLabel.Text = "Searching for an opponent...";
            CancelBtn.Text = "Cancel";
        }
        else
        {
            TitleLabel.Text = gameType == GameType.GameBaduk ? "실시간 바둑 1:1 매칭" : "실시간 오목 1:1 매칭";
        }
    }

    private async void OnCancelClicked(object? sender, EventArgs e)
    {
        NetProcess.SendCancelMatchMessage(_gameType);
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
