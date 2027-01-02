using DependencyHelper;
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
            vm.UID = User.IsGuest ? "이 휴대폰에서만 쓰는 계정입니다." : string.IsNullOrEmpty(User.Uid) ? "계정 ID 미확인" : "계정 ID  " + User.Uid;
            vm.EMail = User.IsGuest ? "게스트 계정" : User.EMail;
            vm.Name = !string.IsNullOrWhiteSpace(User.Name) ? User.Name : User.IsGuest ? "게스트" : "Google 계정";
            vm.ImageUrl = User.ProfileUrl;
            State.Text = User.LoginSuccess ? "서버 연결됨" :
                NetProcess.IsActivate ? "서버 로그인 대기 중" : "로그인 필요";
            PlanLabel.Text = $"이용 중인 플랜  {SubscriptionPlan.FormatTierName(User.IsPremium)}";
            PlanDetailLabel.Text =
                $"카메라 최대 {User.MaxCameras}대 · 송출 {SubscriptionPlan.FormatStreamLimit(User.IsPremium, User.MaxStreamMinutes)} · {SubscriptionPlan.FormatQualityName(User.IsPremium)}";
            AutoCameraSwitch.IsToggled = User.AutoStartCameraMode;
        }

        private void OnAutoCameraToggled(object sender, ToggledEventArgs e)
        {
            User.AutoStartCameraMode = e.Value;
        }

        private bool deletingAccount;

        private async void OnPremiumClicked(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PushAsync(new PremiumPage());
        }

        private async void OnTutorialClicked(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PushAsync(new TutorialPage(openedManually: true));
        }

        private async void OnPrivacyPolicyClicked(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PushAsync(new LegalDocumentPage(LegalDocumentKind.PrivacyPolicy));
        }

        private async void OnTermsOfServiceClicked(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PushAsync(new LegalDocumentPage(LegalDocumentKind.TermsOfService));
        }

        private async void OnDeleteAccountClicked(object sender, EventArgs e)
        {
            if (deletingAccount)
                return;

            if (!User.LoginSuccess)
            {
                await DisplayAlertAsync("계정 삭제", "서버에 로그인된 상태에서만 계정을 삭제할 수 있습니다.", "확인");
                return;
            }

            bool firstConfirm = await DisplayAlertAsync(
                "계정 삭제 (탈퇴)",
                "계정을 삭제하면 아래 데이터가 즉시 영구 삭제되며 복구할 수 없습니다.\n\n" +
                "• 계정 정보 및 자동 로그인 세션\n" +
                "• 등록된 모든 카메라 목록 및 알림 토큰\n" +
                "• 구독 연동 기록 및 문의 내역\n\n" +
                "※ Google Play 정기 구독은 자동으로 해지되지 않습니다. 유료 구독 중인 경우 Google Play 스토어에서 별도로 해지해 주세요.",
                "계속 진행",
                "취소");
            if (!firstConfirm)
                return;

            bool finalConfirm = await DisplayAlertAsync(
                "정말 삭제하시겠습니까?",
                $"계정({(User.IsGuest ? User.Name : User.EMail)})과 연결된 모든 기기에서 로그아웃되며 서버 데이터가 영구 삭제됩니다.",
                "영구 삭제",
                "취소");
            if (!finalConfirm)
                return;

            deletingAccount = true;
            DeleteAccountButton.IsEnabled = false;
            DeleteAccountButton.Text = "계정 삭제 처리 중...";

            var tcs = new TaskCompletionSource<ErrorCode>(TaskCreationOptions.RunContinuationsAsynchronously);
            void Handler(ErrorCode code) => tcs.TrySetResult(code);
            NetProcess.DeleteAccountCompleted += Handler;
            try
            {
                if (!NetProcess.SendDeleteAccount())
                {
                    await DisplayAlertAsync("계정 삭제", "서버 연결이 끊어져 삭제 요청을 보낼 수 없습니다. 잠시 후 다시 시도해 주세요.", "확인");
                    return;
                }

                var completed = await Task.WhenAny(tcs.Task, Task.Delay(10000));
                if (completed != tcs.Task)
                {
                    await DisplayAlertAsync("계정 삭제", "서버 응답 시간이 초과되었습니다. 잠시 후 다시 시도해 주세요.", "확인");
                }
            }
            finally
            {
                NetProcess.DeleteAccountCompleted -= Handler;
                deletingAccount = false;
                DeleteAccountButton.IsEnabled = true;
                DeleteAccountButton.Text = "계정 삭제 (탈퇴)";
            }
        }

        async void OnCheckVersion(object sender, System.EventArgs e)
        {
            if (AppUpdateHelper.IsUpdateRequired(User.Version))
            {
                await AppUpdateHelper.OpenGooglePlayUpdatePageAsync();
                return;
            }

            double current = AppUpdateHelper.GetCurrentAppVersion();
            DependencyService.Get<MethodExt>()?.ShowToast($"현재 최신 버전(v{current:0.##})을 사용 중입니다.");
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
