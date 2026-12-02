using CCA.Popup;
using DependencyHelper;
using Rg.Plugins.Popup.Services;
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Xamarin.Forms;
using Xamarin.Essentials;
using CCA.Page;
using CCA.CustomAdMobView;
using System.Threading;
using System.Runtime;
using System.Diagnostics;

namespace CCA
{
    public partial class MainPage : ContentPage
    {
        //전면광고
        iAd_IterstitialView iIterstitia;

        //보상광고
        iAd_RewardVideoView rewardVideo;

        public MainPage()
        {
            InitializeComponent();

            NetworkProcess();

            iIterstitia = DependencyService.Get<iAd_IterstitialView>();
            rewardVideo = DependencyService.Get<iAd_RewardVideoView>();

            // (2026-12-02 제거) 3초마다 도는 메모리 체크 타이머: 본문이 전부 주석이라 아무 일도 안 했음
        }

        protected override bool OnBackButtonPressed()
        {
           
            return true;
        }

        static public void  NetworkProcess()
        {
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
                            if (NetProcess.client.socket != null && NetProcess.client.socket.Connected)
                            {
                                NetProcess.client.PacketRecvSync();
                                NetProcess.Loop();
                                continue;
                            }
                        }
                        catch (Exception e)
                        {
                            DependencyService.Get<MethodExt>().Notification(e.StackTrace.ToString());
                        }

                        Thread.Sleep(500);
                    }
                });
            }
        }

        void OnTapped(object sender, EventArgs e)
        {
            try
            {
                var sndObject = sender as StackLayout;
                var grid = this.Parent as Grid;

                switch (sndObject.StyleId)
                {
                    case "RegCamera":
                        {
                            var machineid = DependencyService.Get<MethodExt>().MachineId();
                            string Model = DeviceInfo.Model;
                            NetProcess.SendRegCamera(Model,machineid);

                            PopupNavigation.Instance.PushAsync(new CameraPage());
                        }
                        break;
                    case "MyCamera":
                        {
                      //      rewardVideo.ShowAd();
                            NetProcess.SendReqCameraList();
                        }
                        break;
                    case "Qna":
                        {
                            iIterstitia.ShowAd();
                            PopupNavigation.Instance.PushAsync(new QnAPage());
                        }
                        break;
                    case "Setting":
                        {
                            PopupNavigation.Instance.PushAsync(new SettingPage());
                        }
                        break;
                    case "Notice":
                        {
                            NetProcess.SendNOTICE();
                        }
                        break;
                    case "Network":
                        {
                            DependencyService.Get<MethodExt>().ShowToast("곧 업데이트될 예정입니다.");
                            DependencyService.Get<MethodExt>().Purchase("cameraunlimtedlist3");
                        }
                        break;


                }
            }
            catch (Exception ex)
            {
                DependencyService.Get<MethodExt>().Notification(ex.StackTrace.ToString());
            }
        }
    }
}
