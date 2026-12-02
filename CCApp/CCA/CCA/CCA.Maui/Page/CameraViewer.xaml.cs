using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;
using CCA.Navigation;
using System.IO;

namespace CCA.Page
{
    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class CameraViewer : PopupPage
    {
        public string TargetBatteryLevel;
        public string MachinId;
        public Int64 PlayerId;

        // (2026-12-02 삭제) 같은 와이파이 P2P 직접 접속(Client, BITMAP_MESSAGE_REQ 수신) 경로 — 사용처 없음
        public CameraViewer(string _MachinId,Int64 playerId)
        {
            InitializeComponent();

            MachinId = _MachinId;
            PlayerId = playerId;
            Content = new CCA.Droid.CameraPlaybackSurface(this);
        }

        protected override void OnAppearing()
        {
            base.OnAppearing();

            StreamWrapper temp;
            while (NetProcess.Mpeg2Stream.TryDequeue(out temp)) ;
            AV_FRAME_RES av;
            while (NetProcess.AvQueue.TryDequeue(out av)) ;
        }

        protected override void OnDisappearing()
        {
            base.OnDisappearing();

            DirectViewer.Close();
            UdpLink.CloseViewer();
            NetProcess.SendStopStream();
        }
    }
}
