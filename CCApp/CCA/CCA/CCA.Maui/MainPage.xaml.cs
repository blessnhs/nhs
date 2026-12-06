using CCA.Popup;
using DependencyHelper;
using CCA.Navigation;
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Microsoft.Maui.Controls;

using CCA.Page;
using System.Threading;
using System.Runtime;
using System.Diagnostics;

namespace CCA
{
    public partial class MainPage : ContentPage
    {
        public MainPage()
        {
            InitializeComponent();
            UpdatePlanSummary();

            NetworkProcess();


            // (2026-12-02 제거) 3초마다 도는 메모리 체크 타이머: 본문이 전부 주석이라 아무 일도 안 했음
        }

        protected override void OnAppearing()
        {
            base.OnAppearing();
            User.PlanChanged += OnPlanChanged;
            UpdatePlanSummary();
        }

        protected override void OnDisappearing()
        {
            User.PlanChanged -= OnPlanChanged;
            base.OnDisappearing();
        }

        private void OnPlanChanged()
        {
            MainThread.BeginInvokeOnMainThread(UpdatePlanSummary);
        }

        private void UpdatePlanSummary()
        {
            PlanSummaryLabel.Text =
                $"{SubscriptionPlan.FormatTierName(User.IsPremium)} · 카메라 {User.MaxCameras}대 · {SubscriptionPlan.FormatStreamLimit(User.IsPremium, User.MaxStreamMinutes)} · {(User.IsPremium ? "HD" : "SD")}";
        }

        protected override bool OnBackButtonPressed()
        {
           
            return true;
        }

        private static int networkStarted;

        static public void  NetworkProcess()
        {
            if (Interlocked.Exchange(ref networkStarted, 1) != 0)
                return;

            //network
            {


                //network thread
                Task.Run(() =>
                {
                    while(true)
                    {
                        try
                        {
                            // 구글 로그인 전: 예전엔 sleep 없이 continue 해서 CPU 한 코어를 100% 점유했다
                            if (NetProcess.IsActivate == false)
                            {
                                Thread.Sleep(500);
                                continue;
                            }

                            NetProcess.start();

                            // 접속 중이면 쉬지 않고 받는다. (예전: 받을 때마다 500ms sleep → 영상이 0.5초 단위로 몰려오고
                            //  수신 버퍼가 차서 서버 쪽에 계속 쌓여 지연이 점점 늘었다)
                            // PacketRecvSync 는 데이터가 없으면 최대 200ms 기다렸다 돌아온다 (Poll) → 대기 중 CPU 거의 0
                            if (NetProcess.client.socket?.Connected == true)
                            {
                                NetProcess.client.PacketRecvSync();
                                NetProcess.Loop();
                                continue;
                            }
                        }
                        catch (Exception e)
                        {
                            DependencyService.Get<MethodExt>().Notification(e.StackTrace?.ToString() ?? e.Message);
                        }

                        Thread.Sleep(500);
                    }
                });
            }
        }

        async void OnMenuClicked(object sender, EventArgs e)
        {
            if (sender is not Button { CommandParameter: string action })
                return;

            try
            {
                switch (action)
                {
                    case "RegCamera":
                        var platform = DependencyService.Get<MethodExt>()
                            ?? throw new InvalidOperationException("Android services are unavailable.");
                        NetProcess.SendRegCamera(DeviceInfo.Model, platform.MachineId());
                        break;
                    case "MyCamera":
                        NetProcess.SendReqCameraList();
                        break;
                    case "Qna":
                        await PopupNavigation.Instance.PushAsync(new QnAPage());
                        break;
                    case "Setting":
                        await PopupNavigation.Instance.PushAsync(new SettingPage());
                        break;
                    case "Premium":
                        await PopupNavigation.Instance.PushAsync(new PremiumPage());
                        break;
                    case "Notice":
                        NetProcess.SendNOTICE();
                        break;
                    case "Network":
                        DependencyService.Get<MethodExt>()?.ShowToast("곧 업데이트될 예정입니다.");
                        break;
                }
            }
            catch (Exception ex)
            {
                Trace.TraceError("CCA menu action {0}: {1}", action, ex);
            }
        }
    }
}
