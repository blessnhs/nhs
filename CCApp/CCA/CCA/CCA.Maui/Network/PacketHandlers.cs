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
            On<VIEWING_QUOTA_RES>(FreeViewingTime.Receive);

            // 예)
            // On<FOO_RES>(res =>
            // {
            //     MainThread.BeginInvokeOnMainThread(() => { /* UI */ });
            // });

            // 카메라 H.264+AAC 스트림 (HUB 릴레이). 암호화된 샘플은 세션 키로 복호화 후 재생 큐로 전달
            On<AV_FRAME_RES>(res =>
            {
                // 카메라에 다이렉트로 붙어 있으면 HUB 릴레이로 온 것은 버린다 (전환 직후 늦게 도착한 프레임과 섞이지 않게)
                // UDP 중계로 받는 중이어도 마찬가지
                if (DirectViewer.Active || UdpLink.ViewerActive)
                    return;

                if (res.VarSamples.Count > 0 && MediaSessionKeys.TryGetViewerKey("RELAY", out byte[] relayKey))
                {
                    foreach (var s in res.VarSamples)
                    {
                        if (s.VarData.Length == 0)
                            continue;
                        byte[] raw = s.VarData.ToByteArray();
                        if (!MediaCrypto.IsEncrypted(raw))
                            continue;
                        if (!MediaCrypto.TryDecrypt(relayKey, raw, out byte[] plain))
                            return;
                        s.VarData = Google.Protobuf.ByteString.CopyFrom(plain);
                    }
                }
                NetProcess.EnqueueAvFrame(res);
            });

            // 시청자 → 카메라 양방향 음성(말하기) (E2EE 복호화 지원)
            On<TALK_AUDIO_RES>(res =>
            {
                if (res.VarData.Length > 0)
                {
                    byte[] raw = res.VarData.ToByteArray();
                    if (MediaCrypto.IsEncrypted(raw))
                    {
                        if (!MediaSessionKeys.TryGetCameraKey(res.VarFromPlayerId, "TALK", out byte[] talkKey) ||
                            !MediaCrypto.TryDecrypt(talkKey, raw, out byte[] plain))
                            return;
                        res.VarData = Google.Protobuf.ByteString.CopyFrom(plain);
                    }
                }
                NetProcess.EnqueueTalkAudio(res);
            });

            // 카메라 움직임/소리/배터리 부족 감지 실시간 알림 (같은 계정 및 가족 공유 기기에 고우선순위 알림 표시)
            On<CAMERA_ALERT_NTY>(nty =>
            {
                var platform = DependencyService.Get<MethodExt>();
                string myMachineId = platform?.MachineId() ?? "";
                if (!string.IsNullOrEmpty(myMachineId) &&
                    string.Equals(myMachineId, nty.VarMachineId, StringComparison.Ordinal))
                    return;

                string camName = string.IsNullOrWhiteSpace(nty.VarCamName) ? "카메라" : nty.VarCamName;
                string title = nty.VarAlertType == AlertEventType.AlertSound ? "CCA 소리 감지"
                    : nty.VarAlertType == AlertEventType.AlertBatteryLow ? "CCA 배터리 부족 경고"
                    : "CCA 움직임 감지";
                string body = nty.VarAlertType == AlertEventType.AlertSound
                    ? $"{camName}에서 큰 소리가 감지되었습니다. ({nty.VarLevel}%)"
                    : nty.VarAlertType == AlertEventType.AlertBatteryLow
                        ? $"{camName}의 배터리가 부족합니다. ({nty.VarLevel}%)"
                        : $"{camName}에서 움직임이 감지되었습니다. ({nty.VarLevel}%)";

                long tsMs = nty.VarTimestamp > 0 ? nty.VarTimestamp * 1000L : DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
                EventHistoryStore.Add(camName, nty.VarMachineId, nty.VarAlertType, nty.VarLevel, timestampUtcMs: tsMs);

                MainThread.BeginInvokeOnMainThread(() =>
                {
                    platform?.ShowAlertNotification(title, body);
                    platform?.ShowToast($"{title}: {camName}");
                });
            });

            On<RENAME_CAMERA_RES>(res =>
            {
                if (res.VarCode == ErrorCode.Success && User.CamDic.TryGetValue(res.VarMachineId, out var cam))
                    cam.MachineName = res.VarCamName;
                MainThread.BeginInvokeOnMainThread(() => NetProcess.NotifyCameraRenamed(res));
            });

            On<SHARE_CAMERA_RES>(res =>
            {
                MainThread.BeginInvokeOnMainThread(() => NetProcess.NotifyCameraShared(res));
            });

            On<UNSHARE_CAMERA_RES>(res =>
            {
                MainThread.BeginInvokeOnMainThread(() => NetProcess.NotifyCameraUnshared(res));
            });

            On<SHARE_LIST_RES>(res =>
            {
                MainThread.BeginInvokeOnMainThread(() => NetProcess.NotifyShareListReceived(res));
            });

            // 계정 삭제(탈퇴) 응답 처리
            On<DELETE_ACCOUNT_RES>(res =>
            {
                if (res.VarCode == ErrorCode.Success)
                {
                    NetProcess.IsActivate = false;
                    lock (NetProcess.TargetPlayerId)
                        NetProcess.TargetPlayerId.Clear();
                    DirectServer.DropAll();
                    DirectViewer.Close();
                    UdpLink.DropAllSenders();
                    UdpLink.CloseViewer();
                    MediaSessionKeys.ClearCameraKeys();
                    MediaSessionKeys.ClearViewerKey();
                    User.ClearSavedSession();
                    NetProcess.client.ClearSocket();
#if ANDROID
                    CCA.Droid.MainActivity.activity?.ClearGoogleCredentialAfterAccountDelete();
#endif
                }

                MainThread.BeginInvokeOnMainThread(() =>
                {
                    NetProcess.NotifyDeleteAccountResult(res.VarCode);
                    if (res.VarCode == ErrorCode.Success)
                    {
                        DependencyService.Get<MethodExt>()?.ShowToast("계정 및 모든 데이터가 삭제되었습니다.");
                        _ = CCA.Navigation.PopupNavigation.Instance.PopAllAsync();
                    }
                    else
                    {
                        DependencyService.Get<MethodExt>()?.ShowToast("계정 삭제에 실패했습니다. 잠시 후 다시 시도해 주세요.");
                    }
                });
            });

            // ---- add_packet: 이 줄 위에 자동 추가 ----
        }
    }
}
