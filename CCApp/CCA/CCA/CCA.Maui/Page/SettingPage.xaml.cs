using DependencyHelper;
using CCA.Navigation;
using CCA.Navigation;
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text;
using System.Threading.Tasks;

using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace CCA.Page
{

    //MODEL
    class SettingViewModel : INotifyPropertyChanged
    {
        private string _ImageUrl { get; set; }

        public string ImageUrl
        {
            get { return _ImageUrl; }
            set
            {
                _ImageUrl = value;
                OnPropertyChanged(nameof(ImageUrl));
            }
        }

        private string _Name { get; set; }

        public string Name
        {
            get { return _Name; }
            set
            {
                _Name = value;
                OnPropertyChanged(nameof(Name));
            }
        }

        private string _State { get; set; }

        public string State
        {
            get { return _State; }
            set
            {
                _State = value;
                OnPropertyChanged(nameof(State));
            }
        }

        private string _EMail { get; set; }

        public string EMail
        {
            get { return _EMail; }
            set
            {
                _EMail = value;
                OnPropertyChanged(nameof(EMail));
            }
        }

        private string _UID { get; set; }

        public string UID
        {
            get { return _UID; }
            set
            {
                _UID = value;
                OnPropertyChanged(nameof(UID));
            }
        }

        private string _Version { get; set; }

        public string Version
        {
            get { return _Version; }
            set
            {
                _Version = value;
                OnPropertyChanged(nameof(Version));
            }
        }

        public event PropertyChangedEventHandler PropertyChanged;
        protected virtual void OnPropertyChanged([CallerMemberName] string propertyName = null)
        {
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
        }
    }

    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class SettingPage : PopupPage
    {
        SettingViewModel vm = new SettingViewModel();
        private double StepValue = 1.0;
        public SettingPage()
        {
            InitializeComponent();

            vm.Version = VersionTracking.CurrentVersion;
            BindingContext = vm;
            RefreshAccount();
        }

        protected override void OnAppearing()
        {
            base.OnAppearing();
            User.PlanChanged += OnPlanChanged;
            RefreshAccount();
        }

        protected override void OnDisappearing()
        {
            User.PlanChanged -= OnPlanChanged;
            base.OnDisappearing();
        }

        private void OnPlanChanged()
        {
            MainThread.BeginInvokeOnMainThread(RefreshAccount);
        }

        private void RefreshAccount()
        {
            vm.UID = string.IsNullOrEmpty(User.Uid) ? "계정 ID 미확인" : "계정 ID  " + User.Uid;
            vm.EMail = User.EMail;
            vm.Name = string.IsNullOrWhiteSpace(User.Name) ? "Google 계정" : User.Name;
            vm.ImageUrl = User.ProfileUrl;
            State.Text = User.LoginSuccess ? "서버 연결됨" :
                NetProcess.IsActivate ? "서버 로그인 대기 중" : "로그인 필요";
            PlanLabel.Text = $"이용 중인 플랜  {SubscriptionPlan.FormatTierName(User.IsPremium)}";
            PlanDetailLabel.Text =
                $"카메라 최대 {User.MaxCameras}대 · 송출 {SubscriptionPlan.FormatStreamLimit(User.IsPremium, User.MaxStreamMinutes)} · {SubscriptionPlan.FormatQualityName(User.IsPremium)}";
        }

        private async void OnPremiumClicked(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PushAsync(new PremiumPage());
        }

        async void OnCheckVersion(object sender, System.EventArgs e)
        {
            var currentVersion = VersionTracking.CurrentVersion;

            double myversion;
            double.TryParse(currentVersion,out myversion);
            const Double Eps = 0.000000000000001;

            if (Math.Abs(User.Version - myversion) > Eps)
            {
                Browser.OpenAsync("https://play.google.com/store/apps/details?id=antioch.kor.pkg");
                return;
            }
        }

        private async void OnCloseButtonClicked(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PopAsync();
        }

        private async void OnLogoutButtonClicked(object sender, EventArgs e)
        {
            if (PopupNavigation.Instance.PopupStack.Count > 0)
                await PopupNavigation.Instance.PopAsync();

            DependencyService.Get<MethodExt>().Logout();
        }

    }
}
