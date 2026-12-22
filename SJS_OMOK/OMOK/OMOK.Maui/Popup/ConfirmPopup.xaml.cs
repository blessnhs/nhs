using OMOK.Navigation;

namespace OMOK.Popup;

public partial class ConfirmPopup : PopupPage
{
    private readonly Action _onConfirm;

    public ConfirmPopup(Action onConfirm, string? message = null)
    {
        InitializeComponent();
        _onConfirm = onConfirm;
        if (!string.IsNullOrEmpty(message))
            MessageLabel.Text = message;

        if (User.Locale != "ko")
        {
            TitleLabel.Text = "Leave Match";
            if (string.IsNullOrEmpty(message))
                MessageLabel.Text = "Are you sure you want to leave?";
            CancelBtn.Text = "Cancel";
            ConfirmBtn.Text = "Leave";
        }
    }

    private async void OnCancelClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }

    private async void OnConfirmClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
        _onConfirm.Invoke();
    }
}
