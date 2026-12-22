using OMOK.Navigation;
using OMOK.Network;

namespace OMOK.Popup;

public partial class MatchInfoPopup : PopupPage
{
    public MatchInfoPopup()
    {
        InitializeComponent();
        if (User.Locale != "ko")
        {
            TitleLabel.Text = "Real-Time 1:1 Match";
            DescLabel.Text = "Searching for an opponent...";
            CancelBtn.Text = "Cancel";
        }
    }

    private async void OnCancelClicked(object? sender, EventArgs e)
    {
        NetProcess.SendCancelMatchMessage();
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
