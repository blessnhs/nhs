using Antioch.View.Chat.ViewModels;
using DependencyHelper;
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace Antioch.View
{
    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class SettingView : ContentView
    {
        SettingViewModel vm = new SettingViewModel();
        public SettingView()
        {
            InitializeComponent();


            TextSizeSlider.Value = Math.Clamp(User.CacheData.FontSize, 10, 50);
            UpdateTextSizePreview((int)TextSizeSlider.Value);
            TextSizeSlider.ValueChanged += (_, args) =>
            {
                int size = (int)Math.Round(args.NewValue);
                UpdateTextSizePreview(size);
                if (size != User.CacheData.FontSize)
                {
                    User.CacheData.FontSize = size;
                    LocalDataStore.Upsert(User.CacheData);
                }
            };

            KJVOption.IsToggled = User.CacheData.EnalbeKJV;

#if !ANDROID
            loginbutton.IsEnabled = false;
            vm.Message = "Android에서 Google 로그인을 이용할 수 있습니다.";
#endif
            BindingContext = vm;
            RefreshAccountCard();
            RefreshVersion();
        }

        public void UpdateLoginState(string message)
        {
            vm.Message = message;
            RefreshAccountCard();
        }

        internal void RefreshAccountCard()
        {
            bool connected = User.LoginSuccess;
            string name = User.CacheData.UserName;
            accountLabel.Text = connected && !string.IsNullOrWhiteSpace(name) ? name : "로그인";
            accountInitial.Text = connected && !string.IsNullOrWhiteSpace(name)
                ? System.Globalization.StringInfo.GetNextTextElement(name.Trim())
                : "?";
            accountPhoto.Source = connected ? ChatRoomUser.GooglePhoto(User.ProfilePictureUri) : null;
            bool guest = connected && User.IsGuest;
            accountStatus.Text = guest ? "게스트로 로그인됨" : connected ? "로그인됨" : "로그인 필요";
            accountStatus.TextColor = Color.FromArgb(connected ? "#226443" : "#536679");
            loginbutton.IsVisible = !connected || guest;
            guestButton.IsVisible = !connected;
            guestNote.IsVisible = !connected || guest;
            messageLabel.IsVisible = (!connected || guest) && !string.IsNullOrWhiteSpace(vm.Message);
            if (connected && !guest)
                googleAccountSettings.IsVisible = false;
        }


        private void UpdateTextSizePreview(int size)
        {
            TextSizeLabel.FontSize = size;
            TextSizeValue.Text = size.ToString();
        }

        internal void RefreshVersion()
        {
            string version = VersionTracking.CurrentVersion;
            CurrentVersionLabel.Text = $"현재 버전 {version}";
            vm.Version = UpdateAvailable(version) ? "업데이트" : "버전 확인";
        }

        private static bool UpdateAvailable(string version) =>
            double.TryParse(version, System.Globalization.NumberStyles.Float,
                System.Globalization.CultureInfo.InvariantCulture, out double current) && User.Version > current;

        private async void OnCheckVersion(object sender, EventArgs e)
        {
            if (UpdateAvailable(VersionTracking.CurrentVersion))
                await Browser.OpenAsync("https://play.google.com/store/apps/details?id=antioch.kor.pkg");
            else
                await App.Current.Windows[0].Page.DisplayAlertAsync("앱 버전", CurrentVersionLabel.Text, "확인");
        }

        void OnToggledKJV(object sender, ToggledEventArgs e)
        {
            User.CacheData.EnalbeKJV = e.Value;
            LocalDataStore.Upsert(User.CacheData);
        }

        private void OnGoogleAccountSettingsClicked(object sender, EventArgs e)
        {
#if ANDROID
            var activity = Platform.CurrentActivity;
            if (activity == null)
                return;

            try
            {
                using var intent = new Android.Content.Intent(Android.Provider.Settings.ActionSyncSettings);
                activity.StartActivity(intent);
            }
            catch (Exception ex) when (ex is Android.Content.ActivityNotFoundException or Java.Lang.SecurityException)
            {
                UpdateLoginState("Android 설정에서 Google 계정을 확인한 뒤 다시 시도해 주세요.");
            }
#endif
        }

        private const string LoginMethodKey = "LoginMethod";

        /// <summary>마지막에 고른 로그인 방법. 게스트면 GuestDevice.Uid, 구글이면 "google", 고른 적이 없으면 빈 문자열</summary>
        internal static string LastLoginMethod
        {
            get => Preferences.Default.Get(LoginMethodKey, "");
            private set => Preferences.Default.Set(LoginMethodKey, value);
        }

        /// <returns>고른 로그인 방법. 고르지 않고 닫으면 null</returns>
        internal async Task<string> AskLoginMethodAsync()
        {
            const string google = "Google로 로그인";
            const string guest = "게스트로 시작";
            string choice = await App.Current.Windows[0].Page.DisplayActionSheetAsync("로그인 방법", "나중에", null, google, guest);
            return choice == google ? "google" : choice == guest ? GuestDevice.Uid : null;
        }

        internal void SignInAsGuest()
        {
            if (User.LoginSuccess)
                return;

            LastLoginMethod = GuestDevice.Uid;
            NetProcess.QueueGuestLogin();
            UpdateLoginState("HUB에서 게스트 로그인 확인 중…");
        }

        private void OnGuestClicked(object sender, EventArgs e) => SignInAsGuest();

        private async void login_btn(object sender, EventArgs e)
        {
#if ANDROID
            await SignInWithGoogleAsync();
#endif
        }

#if ANDROID
        internal async Task<bool> SignInWithGoogleAsync(System.Threading.CancellationToken token = default)
        {
            if ((User.LoginSuccess && !User.IsGuest) || !loginbutton.IsEnabled || token.IsCancellationRequested)
                return false;

            loginbutton.IsEnabled = false;
            googleAccountSettings.IsVisible = false;
            try
            {
                var credential = await GoogleSignIn.RequestAsync(token);
                token.ThrowIfCancellationRequested();
                NetProcess.QueueGoogleLogin(credential.Subject, credential.Token, credential.Expires, credential.PictureUri);
                LastLoginMethod = "google";
                if (User.LoginSuccess && NetProcess.client.socket is { } guestConnection)
                {
                    // 게스트 접속을 끊으면, 다시 접속하면서 위에서 넣어 둔 구글 계정으로 로그인한다.
                    User.RoomIdList.Clear();
                    NetProcess.client.Disconnect(guestConnection);
                }
                UpdateLoginState("HUB에서 로그인 확인 중…");
                return false;
            }
            catch (OperationCanceledException) when (token.IsCancellationRequested)
            {
                return false;
            }
            catch (OperationCanceledException)
            {
                UpdateLoginState("Google 로그인을 취소했습니다.");
                return false;
            }
            catch (TimeoutException)
            {
                UpdateLoginState("Google 로그인 시간이 초과됐습니다. 다시 시도해 주세요.");
                return true;
            }
            catch (GoogleSignIn.CredentialFailure ex)
            {
                UpdateLoginState(ex.Message);
                googleAccountSettings.IsVisible = ex.RetryWithAccountPicker;
                return true;
            }
            catch (Exception)
            {
                UpdateLoginState("Google 로그인에 실패했습니다. Android OAuth 등록을 확인해 주세요.");
                return true;
            }
            finally
            {
                loginbutton.IsEnabled = true;
            }
        }
#endif
    }
}
