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
            accountLabel.Text = connected && !string.IsNullOrWhiteSpace(name) ? name : "Google 로그인";
            accountInitial.Text = connected && !string.IsNullOrWhiteSpace(name)
                ? System.Globalization.StringInfo.GetNextTextElement(name.Trim())
                : "G";
            accountPhoto.Source = connected ? ChatRoomUser.GooglePhoto(User.ProfilePictureUri) : null;
            accountStatus.Text = connected ? "로그인됨" : "로그인 필요";
            accountStatus.TextColor = Color.FromArgb(connected ? "#226443" : "#536679");
            loginbutton.IsVisible = !connected;
            messageLabel.IsVisible = !connected && !string.IsNullOrWhiteSpace(vm.Message);
            if (connected)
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

        private async void login_btn(object sender, EventArgs e)
        {
#if ANDROID
            await SignInWithGoogleAsync();
#endif
        }

#if ANDROID
        internal async Task<bool> SignInWithGoogleAsync(System.Threading.CancellationToken token = default)
        {
            if (User.LoginSuccess || !loginbutton.IsEnabled || token.IsCancellationRequested)
                return false;

            loginbutton.IsEnabled = false;
            googleAccountSettings.IsVisible = false;
            try
            {
                var credential = await GoogleSignIn.RequestAsync(token);
                token.ThrowIfCancellationRequested();
                NetProcess.QueueGoogleLogin(credential.Subject, credential.Token, credential.Expires, credential.PictureUri);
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
