
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace Antioch.View
{
    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class Confirm : ContentPage
    {
    private    Confirm(string message)
        {
            InitializeComponent();


#if GLOBAL
            {
                Label1.Text = message;
                OKButton.Text = "OK";
                CancelButton.Text = "Cancel";
            }
#else
            {
                Label1.Text = message;
                OKButton.Text = "확인";
                CancelButton.Text = "취소";
            }
#endif
        }

        public Confirm()
        {
        }

        void OnYesClicked(object sender, System.EventArgs e)
        {
            Navigation.PopModalAsync();
        }

        void OnNoClicked(object sender, System.EventArgs e)
        {
             Navigation.PopModalAsync();
        }
    }
}