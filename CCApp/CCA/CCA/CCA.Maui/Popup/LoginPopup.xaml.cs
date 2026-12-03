using CCA.Navigation;
using CCA.Navigation;
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;

using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace CCA.Popup
{
    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class LoginPopup : PopupPage
    {
        public LoginPopup()
        {
            InitializeComponent();
        }


        private async void OnCloseButtonTapped(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PopAsync();
        }
        private async void OnLogin(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.RemovePageAsync(this);
            DependencyService.Get<DependencyHelper.MethodExt>()?.Logout();
        }
    }
}
