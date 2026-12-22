using OMOK.Navigation;

namespace OMOK.Popup;

public partial class LoadingPopup : PopupPage
{
    public LoadingPopup(string message = "서버 연결 중...")
    {
        InitializeComponent();
        StatusLabel.Text = message;
    }
}
