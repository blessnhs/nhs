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
        private double StepValue = 1.0;
        public SettingView()
        {
            InitializeComponent();

            vm.BtnMessage = "Sign in with Google";
            vm.Version = "Newest version";

            {
                var currentVersion = VersionTracking.CurrentVersion;

                double myversion = 0;
                double.TryParse(currentVersion,out myversion);
                const Double Eps = 0.000000000000001;

                if (Math.Abs(User.Version - myversion) > Eps)
                {
                    vm.Version = "Updatable";
                }
            }

            TextSizeSlider.Value = User.CacheData.FontSize;

            TextSizeSlider.ValueChanged += (sender, args) =>
            {
                var newStep = Math.Round(args.NewValue / StepValue);

                Slider SliderMain = sender as Slider;

                SliderMain.Value = newStep * StepValue;

                User.CacheData.FontSize = (int)args.NewValue;

                TextSizeLabel.FontSize = (int)args.NewValue;

                LocalDataStore.Upsert(User.CacheData);

                Device.BeginInvokeOnMainThread(() =>
                {
                    User.OnceVersionNotify = true;
                    DependencyService.Get<Toast>()?.Notification("New Version Updated");
                });
            };

            KJVOption.IsToggled = User.CacheData.EnalbeKJV;

            accountLabel.Text = User.CacheData.UserName;
#if !ANDROID
            loginbutton.IsEnabled = false;
            vm.Message = "Google sign-in is available on Android.";
#endif
            BindingContext = vm;
        }

        public void UpdateLoginState(string message)
        {
            vm.Message = message;
            accountLabel.Text = User.CacheData.UserName;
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

        void OnToggledKJV(object sender, ToggledEventArgs e)
        {
            User.CacheData.EnalbeKJV = e.Value;
            LocalDataStore.Upsert(User.CacheData);
        }

        async void login_btn(object sender, EventArgs e)
        {
#if ANDROID
            if (User.LoginSuccess)
                return;

            loginbutton.IsEnabled = false;
            try
            {
                var credential = await GoogleSignIn.RequestAsync();
                NetProcess.QueueGoogleLogin(credential.Subject, credential.Token, credential.Expires);
                UpdateLoginState("Signing in to HUB…");
            }
            catch (OperationCanceledException)
            {
                UpdateLoginState("Google sign-in canceled.");
            }
            catch (TimeoutException)
            {
                UpdateLoginState("Google sign-in timed out. Try again.");
            }
            catch (GoogleSignIn.CredentialFailure ex)
            {
                UpdateLoginState(ex.Message);
            }
            catch (Exception)
            {
                UpdateLoginState("Google sign-in failed. Verify the Android OAuth registration.");
            }
            finally
            {
                loginbutton.IsEnabled = true;
            }
#endif
        }
    }
}