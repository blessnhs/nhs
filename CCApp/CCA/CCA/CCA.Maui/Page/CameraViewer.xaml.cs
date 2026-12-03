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
        private readonly CCA.Droid.CameraPlaybackSurface playback;
        private bool micOn = true;

        // (2026-12-02 삭제) 같은 와이파이 P2P 직접 접속(Client, BITMAP_MESSAGE_REQ 수신) 경로 — 사용처 없음
        public CameraViewer(string _MachinId,Int64 playerId)
        {
            InitializeComponent();

            MachinId = _MachinId;
            PlayerId = playerId;
            if (User.CamDic.TryGetValue(MachinId, out var camera) && !string.IsNullOrWhiteSpace(camera.MachineName))
                CameraTitle.Text = camera.MachineName;

            playback = new CCA.Droid.CameraPlaybackSurface(this);
            PlaybackHost.Children.Add(playback);
        }

        internal void UpdatePlaybackStatus(bool hasVideo, int width, int height)
        {
            string battery = int.TryParse(TargetBatteryLevel, out var level) && level >= 0
                ? $"배터리 {level}%"
                : "배터리 —";
            string route = DirectViewer.Active ? "직접 연결" : UdpLink.ViewerActive ? "UDP 중계" : "HUB 중계";
            ViewerStatus.Text = hasVideo ? $"{width} × {height}  ·  {route}  ·  {battery}" : $"영상 연결 중  ·  {battery}";
        }

        private void OnControl(object sender, EventArgs e)
        {
            if (sender is not Button { CommandParameter: string command })
                return;

            switch (command)
            {
                case "mic":
                    NetProcess.SendCameraControl(MachinId, PlayerId, CameraControlType.Mic);
                    micOn = !micOn;
                    MicButton.Text = micOn ? "마이크 켜짐" : "마이크 꺼짐";
                    break;
                case "switch":
                    NetProcess.SendCameraControl(MachinId, PlayerId, CameraControlType.SwitchCamera);
                    break;
                case "flash":
                    NetProcess.SendCameraControl(MachinId, PlayerId, CameraControlType.Flash);
                    break;
                case "left":
                    playback.RotateBy(-90);
                    break;
                case "right":
                    playback.RotateBy(90);
                    break;
            }
        }

        private async void OnClose(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.RemovePageAsync(this);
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
