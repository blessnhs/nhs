using System;
using Microsoft.Maui.Controls;
using DependencyHelper;

namespace CCA
{
    // 새 패킷의 수신 처리는 여기에 추가한다. (HUB\tools\add_packet 이 자동으로 추가)
    // 사용법은 Network/Packet.cs 상단 주석 참고.
    public static partial class Packet
    {
        static void RegisterAll()
        {
            // 예)
            // On<FOO_RES>(res =>
            // {
            //     MainThread.BeginInvokeOnMainThread(() => { /* UI */ });
            // });

            // 카메라 H.264+AAC 스트림. 디코딩/재생은 플랫폼 플레이어(Android: AvStreamPlayer)가 큐에서 꺼내 처리
            On<AV_FRAME_RES>(res =>
            {
                // 카메라에 다이렉트로 붙어 있으면 HUB 릴레이로 온 것은 버린다 (전환 직후 늦게 도착한 프레임과 섞이지 않게)
                // UDP 중계로 받는 중이어도 마찬가지
                if (DirectViewer.Active || UdpLink.ViewerActive)
                    return;
                NetProcess.EnqueueAvFrame(res);
            });

            // 시청자 → 카메라 양방향 음성(말하기)
            On<TALK_AUDIO_RES>(NetProcess.EnqueueTalkAudio);

            // 카메라 움직임/소리 감지 실시간 알림 (같은 계정 다른 기기에 고우선순위 알림 표시)
            On<CAMERA_ALERT_NTY>(nty =>
            {
                var platform = DependencyService.Get<MethodExt>();
                string myMachineId = platform?.MachineId() ?? "";
                if (!string.IsNullOrEmpty(myMachineId) &&
                    string.Equals(myMachineId, nty.VarMachineId, StringComparison.Ordinal))
                    return;

                string camName = string.IsNullOrWhiteSpace(nty.VarCamName) ? "카메라" : nty.VarCamName;
                bool isSound = nty.VarAlertType == AlertEventType.AlertSound;
                string title = isSound ? "CCA 소리 감지" : "CCA 움직임 감지";
                string body = isSound
                    ? $"{camName}에서 큰 소리가 감지되었습니다. ({nty.VarLevel}%)"
                    : $"{camName}에서 움직임이 감지되었습니다. ({nty.VarLevel}%)";

                MainThread.BeginInvokeOnMainThread(() =>
                {
                    platform?.ShowAlertNotification(title, body);
                    platform?.ShowToast($"{title}: {camName}");
                });
            });

            // ---- add_packet: 이 줄 위에 자동 추가 ----
        }
    }
}
