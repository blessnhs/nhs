#define GLOBAL


using System;
using System.Threading.Tasks;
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

            SQLitePCL.Batteries_V2.Init();
            SQLLiteDB.LoadCacheData();


        }


        protected override Window CreateWindow(IActivationState activationState) => new Window(new MainPage());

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
