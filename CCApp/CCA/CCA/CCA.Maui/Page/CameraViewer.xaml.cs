using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;
using CCA.Navigation;
using DependencyHelper;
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
        private readonly CCA.Droid.TalkAudioSender talkSender = new();
        private bool micOn = true;
        private bool nightOn;
        private readonly bool canControl = true;
        private const int ViewingReportIntervalSeconds = 5;
        private int viewingTimerGeneration;
        private int pendingViewingSeconds;
        private long lastRenderedFrame;

        internal void OnVideoFrameRendered() => lastRenderedFrame = Environment.TickCount64;

        // (2026-12-02 삭제) 같은 와이파이 P2P 직접 접속(Client, BITMAP_MESSAGE_REQ 수신) 경로 — 사용처 없음
        public CameraViewer(string _MachinId,Int64 playerId)
        {
            InitializeComponent();

            MachinId = _MachinId;
            PlayerId = playerId;
            if (User.CamDic.TryGetValue(MachinId, out var camera))
            {
                if (!string.IsNullOrWhiteSpace(camera.MachineName))
                    CameraTitle.Text = camera.IsShared
                        ? $"{camera.MachineName} ({(camera.CanControl ? "공유·제어" : "공유·시청전용")})"
                        : camera.MachineName;
                canControl = camera.CanControl;
            }

            if (!canControl)
            {
                RemoteControlRow1.IsVisible = false;
                TalkButton.IsEnabled = false;
                TalkButton.Text = "시청 전용";
            }

            playback = new CCA.Droid.CameraPlaybackSurface(this);
            PlaybackHost.Children.Add(playback);
        }

        internal void UpdatePlaybackStatus(bool hasVideo, int width, int height)
        {
            string battery = int.TryParse(TargetBatteryLevel, out var level) && level >= 0
                ? $"배터리 {level}%"
                : "배터리 —";
            string route = DirectViewer.Active ? "직접 TCP"
                : UdpLink.ViewerP2pActive ? "P2P UDP"
                : UdpLink.ViewerActive ? "UDP 중계"
                : "HUB 중계";
            float zoom = playback.ZoomScale;
            string zoomTag = zoom > 1.05f ? $"  ·  {zoom:0.0}x" : "";
            ViewerStatus.Text = hasVideo ? $"{width} × {height}  ·  {route}{zoomTag}  ·  {battery}" : $"영상 연결 중  ·  {battery}";
            UpdateRecordButton();
            if (canControl)
                UpdateTalkButton();
        }

        private void UpdateTalkButton()
        {
            if (talkSender.IsTalking)
            {
                TalkButton.Text = "● 말하기 종료";
                TalkButton.BackgroundColor = Color.FromArgb("#086653");
                TalkButton.TextColor = Colors.White;
            }
            else
            {
                TalkButton.Text = User.IsPremium ? "말하기" : "말하기 (프리미엄)";
                TalkButton.ClearValue(Button.BackgroundColorProperty);
                TalkButton.ClearValue(Button.TextColorProperty);
            }
        }

        private void StopTalk()
        {
            if (!talkSender.IsTalking)
                return;
            talkSender.Stop();
            UpdateTalkButton();
        }

        internal void OnRecordingEndedUnexpectedly(CCA.Droid.RecordingResult result)
        {
            UpdateRecordButton();
            NotifyRecordingResult(result);
        }

        private void UpdateRecordButton()
        {
            var started = playback.RecordingStartedAtUtc;
            if (started.HasValue)
            {
                var elapsed = DateTime.UtcNow - started.Value;
                if (elapsed < TimeSpan.Zero)
                    elapsed = TimeSpan.Zero;
                string timeText = elapsed.TotalHours >= 1
                    ? $"{(int)elapsed.TotalHours:D2}:{elapsed:mm\\:ss}"
                    : $"{elapsed:mm\\:ss}";
                RecordButton.Text = $"● {timeText}  저장 종료";
                RecordButton.BackgroundColor = Color.FromArgb("#B91C1C");
                RecordButton.TextColor = Colors.White;
            }
            else
            {
                RecordButton.Text = "저장 시작";
                RecordButton.ClearValue(Button.BackgroundColorProperty);
                RecordButton.ClearValue(Button.TextColorProperty);
            }
        }

        private void StopRecordingAndNotify()
        {
            if (!playback.IsRecording)
                return;
            var result = playback.StopRecording();
            UpdateRecordButton();
            NotifyRecordingResult(result);
        }

        private static void NotifyRecordingResult(CCA.Droid.RecordingResult result)
        {
            if (result == null)
                return;
            string message = result.Saved
                ? (string.IsNullOrEmpty(result.ErrorMessage)
                    ? $"저장 완료: {result.DisplayPath}"
                    : $"{result.ErrorMessage} ({result.DisplayPath})")
                : (result.ErrorMessage ?? "저장된 영상이 없습니다.");
            DependencyService.Get<MethodExt>()?.ShowToast(message);
        }

        private void OnControl(object sender, EventArgs e)
        {
            if (sender is not Button { CommandParameter: string command })
                return;

            switch (command)
            {
                case "record":
                    if (playback.IsRecording)
                    {
                        StopRecordingAndNotify();
                    }
                    else
                    {
                        if (playback.StartRecording(out string error))
                        {
                            UpdateRecordButton();
                        }
                        else if (!string.IsNullOrEmpty(error))
                        {
                            DependencyService.Get<MethodExt>()?.ShowToast(error);
                        }
                    }
                    break;
                case "talk":
                    if (!canControl)
                    {
                        DependencyService.Get<MethodExt>()?.ShowToast("시청 전용 공유 카메라에서는 말하기를 사용할 수 없습니다.");
                        break;
                    }
                    if (talkSender.IsTalking)
                    {
                        StopTalk();
                    }
                    else if (!User.IsPremium)
                    {
                        DependencyService.Get<MethodExt>()?.ShowToast("양방향 음성(말하기)은 프리미엄 전용 기능입니다.");
                        _ = PopupNavigation.Instance.ReplaceTopAsync(this, () => new PremiumPage());
                    }
                    else
                    {
                        if (talkSender.Start(PlayerId, out string talkError))
                        {
                            UpdateTalkButton();
                        }
                        else if (!string.IsNullOrEmpty(talkError))
                        {
                            DependencyService.Get<MethodExt>()?.ShowToast(talkError);
                        }
                    }
                    break;
                case "mic":
                    if (!canControl) break;
                    NetProcess.SendCameraControl(MachinId, PlayerId, CameraControlType.Mic);
                    micOn = !micOn;
                    MicButton.Text = micOn ? "마이크 ON" : "마이크 OFF";
                    break;
                case "switch":
                    if (!canControl) break;
                    NetProcess.SendCameraControl(MachinId, PlayerId, CameraControlType.SwitchCamera);
                    break;
                case "flash":
                    if (!canControl) break;
                    NetProcess.SendCameraControl(MachinId, PlayerId, CameraControlType.Flash);
                    break;
                case "night":
                    if (!canControl) break;
                    NetProcess.SendCameraControl(MachinId, PlayerId, CameraControlType.NightMode);
                    nightOn = !nightOn;
                    NightButton.Text = nightOn ? "야간 ON" : "야간";
                    break;
                case "left":
                    playback.RotateBy(-90);
                    break;
                case "right":
                    playback.RotateBy(90);
                    break;
            }
        }

        private async void OnOpenDriveClips(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.ReplaceTopAsync(this, () => new EventClipsPage(startOnDriveTab: true));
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
            UpdateTalkButton();
            lastRenderedFrame = 0;
            StartViewingTimer();
        }

        protected override void OnDisappearing()
        {
            base.OnDisappearing();

            viewingTimerGeneration++;
            if (pendingViewingSeconds > 0)
            {
                int seconds = pendingViewingSeconds;
                pendingViewingSeconds = 0;
                _ = FreeViewingTime.UpdateAsync(seconds: seconds);
            }

            StopTalk();
            StopRecordingAndNotify();
            DirectViewer.Close();
            UdpLink.CloseViewer();
            MediaSessionKeys.ClearViewerKey();
            NetProcess.SendStopStream(PlayerId);
        }

        private async void StartViewingTimer()
        {
            int generation = ++viewingTimerGeneration;
            int reportAfterSeconds = ViewingReportIntervalSeconds;
            using var timer = new PeriodicTimer(TimeSpan.FromSeconds(1));
            while (await timer.WaitForNextTickAsync() && generation == viewingTimerGeneration)
            {
                if (lastRenderedFrame == 0 || Environment.TickCount64 - lastRenderedFrame > 1000)
                    continue;
                pendingViewingSeconds++;
                if (pendingViewingSeconds < reportAfterSeconds)
                    continue;

                int seconds = pendingViewingSeconds;
                pendingViewingSeconds = 0;
                var quota = await FreeViewingTime.UpdateAsync(seconds: seconds);
                if (generation != viewingTimerGeneration)
                    return;
                if (quota != null && (quota.VarIsPremium || quota.VarRemainingSeconds > 0))
                {
                    reportAfterSeconds = quota.VarIsPremium
                        ? ViewingReportIntervalSeconds
                        : Math.Min(ViewingReportIntervalSeconds, quota.VarRemainingSeconds);
                    continue;
                }
                DependencyService.Get<MethodExt>()?.ShowToast(quota == null
                    ? "서버에서 시청 시간을 확인하지 못했습니다."
                    : "오늘의 시청 시간이 끝났습니다.");
                await PopupNavigation.Instance.RemovePageAsync(this);
                return;
            }
        }
    }
}
