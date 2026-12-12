#define GLOBAL


using System;
using System.Linq;
using System.Threading;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;


namespace Antioch
{
    public partial class App : Application
    {
        public App()
        {
            System.Text.Encoding.RegisterProvider(System.Text.CodePagesEncodingProvider.Instance);
            InitializeComponent();

            LocalDataStore.LoadCacheData();
            LocalDataStore.SaveFailed += ShowReadingSaveError;


        }


        private int readingErrorVisible;

        private void ShowReadingSaveError()
        {
            if (Interlocked.Exchange(ref readingErrorVisible, 1) != 0)
                return;

            MainThread.BeginInvokeOnMainThread(async () =>
            {
                try
                {
                    var page = Windows.FirstOrDefault()?.Page;
                    if (page != null)
                        await page.DisplayAlertAsync("저장 오류", "읽기 데이터를 저장할 수 없습니다. 저장 공간이나 접근 권한을 확인해 주세요.", "확인");
                }
                finally
                {
                    Interlocked.Exchange(ref readingErrorVisible, 0);
                }
            });
        }

        protected override Window CreateWindow(IActivationState activationState) => new Window(new MainPage()) { Title = "말씀마루" };

        protected override void OnStart()
        {
        }

        protected override void OnSleep()
        {
        }

        protected override void OnResume()
        {
        }
    }
}
