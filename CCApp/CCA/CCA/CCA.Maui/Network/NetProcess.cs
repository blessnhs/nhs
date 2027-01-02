using Google.Protobuf;
using System;
using System.IO;

using System.Text;
using System.Net;
using System.Threading;
using System.Collections.Concurrent;
using Microsoft.Maui.Controls;
using System.Linq;
using DependencyHelper;
using CCA.Navigation;
using CCA.Page;
using System.Collections.Generic;

namespace CCA
{
    public static class NetProcess
    {

        static public volatile bool IsActivate = false;

        static public Client client = new Client();

        public const string ServerHost = "blessnhs.iptime.org";
        public const int ServerPort = 20000;
        public const int ServerUdpPort = ServerPort + 1;   // Front UDP 중계 첫 포트. Front 는 +1~+3 (20001~20003) 을 열고 UdpLink 가 세션마다 나눠 씀. 공유기 UDP 20001~20003 포트포워딩 필요

        /// 서버(Front) 공인 IP. 서버와 같은 공유기 뒤에 있는 카메라의 공인 주소로도 쓴다 (DirectViewer)
        public static volatile string ServerIp;

        private static uint frontAttempt = (uint)Random.Shared.Next();
        private static long nextConnectAttempt;
        private static long loginDeadline;
        private static int reconnectFailures;

        private static DateTime notice_time = new DateTime();

        internal static void ResetReconnectBackoff()
        {
            reconnectFailures = 0;
            nextConnectAttempt = 0;
        }

        static public void start()
        {
            long now = Environment.TickCount64;
            if (client.socket?.Connected == true)
            {
                if (!User.LoginSuccess && now >= loginDeadline)
                {
                    System.Diagnostics.Trace.TraceWarning("Front login response timed out.");
                    client.ClearSocket();
                }
            }

            if (client.socket?.Connected != true)
            {
                User.LoginSuccess = false;
                if (now < nextConnectAttempt)
                    return;

                int delay = 1000 << Math.Min(reconnectFailures, 4);
                reconnectFailures = Math.Min(reconnectFailures + 1, 4);
                nextConnectAttempt = now + delay + Random.Shared.Next(0, 500);
                try
                {
                    var addresses = Dns.GetHostAddresses(ServerHost, System.Net.Sockets.AddressFamily.InterNetwork);
                    if (addresses.Length == 0)
                        return;

                    Array.Sort(addresses, (left, right) => string.CompareOrdinal(left.ToString(), right.ToString()));
                    var ip = addresses[(int)(frontAttempt++ % (uint)addresses.Length)].ToString();
                    if (!client.StartClient3(ip, ServerPort))
                        return;

                    loginDeadline = Environment.TickCount64 + 30000;
                }
                catch (System.Net.Sockets.SocketException ex)
                {
                    System.Diagnostics.Trace.TraceWarning("Front DNS lookup failed: {0}", ex.SocketErrorCode);
                    return;
                }
            }

            if (!User.LoginSuccess)
                return;

            if (notice_time < DateTime.Now)
            {

                  SendMailList();

                //SendAlaram();

                //SendRoomList();

                notice_time = DateTime.Now.AddSeconds(60 * 1);
            }
        }

        // (2026-12-02 삭제) JpegStream / AudioStream : 구버전 BITMAP_MESSAGE / AUDIO_MESSAGE 수신 큐

        public static ConcurrentQueue<StreamWrapper> Mpeg2Stream = new ConcurrentQueue<StreamWrapper>();

        // H.264 + AAC 스트림 (AV_FRAME_RES). Network/PacketHandlers.cs 에서 채우고 플랫폼 플레이어가 소비
        public static ConcurrentQueue<AV_FRAME_RES> AvQueue = new ConcurrentQueue<AV_FRAME_RES>();

        // 시청자 → 카메라 양방향 음성(말하기) 수신 큐 (TALK_AUDIO_RES)
        public static ConcurrentQueue<TALK_AUDIO_RES> TalkQueue = new ConcurrentQueue<TALK_AUDIO_RES>();

        static public void EnqueueTalkAudio(TALK_AUDIO_RES res)
        {
            if (TalkQueue.Count > 50)
            {
                while (TalkQueue.TryDequeue(out _)) { }
            }
            TalkQueue.Enqueue(res);
        }

        static public bool SendTalkAudio(long toPlayerId, int sampleRate, byte[] pcmData, bool end)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return false;

            byte[] wireData = pcmData;
            if (pcmData != null && pcmData.Length > 0 && MediaSessionKeys.TryGetViewerKey("TALK", out byte[] talkKey))
                wireData = MediaCrypto.Encrypt(talkKey, pcmData);

            var msg = new TALK_AUDIO_REQ
            {
                VarToPlayerId = toPlayerId,
                VarSampleRate = sampleRate,
                VarData = wireData != null && wireData.Length > 0 ? ByteString.CopyFrom(wireData) : ByteString.Empty,
                VarEnd = end,
            };

            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktTalkAudioReq, bytes, bytes.Length, false);
        }

        static public bool SendRegisterPushToken(string fcmToken)
        {
            if (string.IsNullOrWhiteSpace(fcmToken) || client == null || client.socket == null || client.socket.Connected == false)
                return false;

            string machineId = DependencyService.Get<MethodExt>()?.MachineId() ?? "";
            var msg = new REGISTER_PUSH_TOKEN_REQ
            {
                VarMachineId = machineId,
                VarFcmToken = fcmToken,
                VarPlatform = "android",
            };
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktRegisterPushTokenReq, bytes, bytes.Length);
        }

        static public bool SendCameraAlert(AlertEventType alertType, int level)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return false;

            string machineId = DependencyService.Get<MethodExt>()?.MachineId() ?? "";
            var msg = new CAMERA_ALERT_REQ
            {
                VarMachineId = machineId,
                VarCamName = DeviceInfo.Model ?? "카메라",
                VarAlertType = alertType,
                VarLevel = level,
                VarTimestamp = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
            };
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktCameraAlertReq, bytes, bytes.Length);
        }

        /// 수신한 AV_FRAME_RES 를 재생 큐에 넣는다 (HUB 릴레이 / 다이렉트 공통)
        static public void EnqueueAvFrame(AV_FRAME_RES res)
        {
            // 시청 화면이 없거나 플레이어가 멈춰 있으면 무한히 쌓이지 않게
            if (AvQueue.Count > 600)
            {
                AV_FRAME_RES drop;
                while (AvQueue.TryDequeue(out drop)) ;
            }
            AvQueue.Enqueue(res);
        }

        /// 카메라 → 시청자(TargetPlayerId) 로 영상/음성 샘플 묶음 전송. 이미 압축된 데이터라 gzip 안 함
        /// 시청자마다 독립적으로 아래 우선순위로 전송 (여러 시청자가 서로 다른 경로여도 동시 전송):
        ///  1. 다이렉트 TCP 소켓 리슨 (DirectServer)
        ///  2. 홀펀칭 P2P UDP 직통 (UdpLink, P2pActive=true)
        ///  3. Front UDP 중계 (UdpLink, P2pActive=false)
        ///  4. Front → HUB → Front → CCA TCP 릴레이 (AV_FRAME_REQ)
        static public bool SendAvFrame(System.Collections.Generic.IList<AV_SAMPLE> samples, int width, int height, int rotation)
        {
            long[] targets;
            lock (TargetPlayerId)
            {
                if (TargetPlayerId.Count == 0)
                    return false;
                targets = TargetPlayerId.ToArray();
            }

            var relay = new List<long>(targets.Length);
            byte[] directBytes = null;
            foreach (var pid in targets)
            {
                bool direct = DirectServer.HasPeer(pid);
                bool udp = !direct && UdpLink.CanSend(pid);
                if (direct || udp)
                {
                    if (directBytes == null)
                    {
                        AV_FRAME_RES res = new AV_FRAME_RES();
                        res.VarWidth = width;
                        res.VarHeight = height;
                        res.VarRotation = rotation;
                        res.VarSamples.Add(samples);
                        directBytes = res.ToByteArray();
                    }
                    if (direct && DirectServer.Send(pid, directBytes))
                        continue;
                    if (!direct && UdpLink.Send(pid, directBytes))
                        continue;
                }
                relay.Add(pid);
            }

            if (relay.Count == 0)
                return true;

            if (client == null || client.socket == null || client.socket.Connected == false)
                return false;

            bool allOk = true;
            var plainRelay = new List<long>();
            foreach (var pid in relay)
            {
                if (MediaSessionKeys.TryGetCameraKey(pid, "RELAY", out byte[] relayKey))
                {
                    AV_FRAME_REQ encMsg = new AV_FRAME_REQ();
                    encMsg.VarWidth = width;
                    encMsg.VarHeight = height;
                    encMsg.VarRotation = rotation;
                    encMsg.VarToPlayerId.Add(pid);
                    foreach (var s in samples)
                    {
                        var cloned = s.Clone();
                        byte[] raw = cloned.VarData.ToByteArray();
                        if (raw.Length > 0)
                            cloned.VarData = ByteString.CopyFrom(MediaCrypto.Encrypt(relayKey, raw));
                        encMsg.VarSamples.Add(cloned);
                    }
                    byte[] encBytes = encMsg.ToByteArray();
                    if (!client.WritePacket((int)PROTOCOL.IdPktAvFrameReq, encBytes, encBytes.Length, false))
                        allOk = false;
                }
                else
                {
                    plainRelay.Add(pid);
                }
            }

            if (plainRelay.Count > 0)
            {
                AV_FRAME_REQ message = new AV_FRAME_REQ();
                message.VarWidth = width;
                message.VarHeight = height;
                message.VarRotation = rotation;
                message.VarToPlayerId.Add(plainRelay);
                message.VarSamples.Add(samples);

                byte[] bytes = message.ToByteArray();
                if (!client.WritePacket((int)PROTOCOL.IdPktAvFrameReq, bytes, bytes.Length, false))
                    allOk = false;
            }
            return allOk;
        }
        public static List<long> TargetPlayerId = new List<long>();
        public static int TargetBatteryGage;

        static public void Loop()
        {

            var connection = client.socket;
            if (connection?.Connected != true)
                return;

            CompletePacket data;
            while (ReferenceEquals(connection, client.socket) && client.PacketQueue.TryDequeue(out data))
            {
                if (data == null) return;

                try
                {
                    // Packet.On<T>(...) 으로 등록된 핸들러 우선 (Network/PacketHandlers.cs)
                    if (Packet.Dispatch(data))
                        continue;

                    switch (data.Protocol)
                    {
                        case (int)PROTOCOL.IdPktVersionRes:
                            {
                                VERSION_RES res = new VERSION_RES();
                                res = VERSION_RES.Parser.ParseFrom(data.Data);

                                User.Version = res.VarVersion;
                                ErrorReporter.FlushPending();

                                if (AppUpdateHelper.IsUpdateRequired(res.VarVersion) && User.OnceVersionNotify == false)
                                {
                                    User.OnceVersionNotify = true;
                                    double myVersion = AppUpdateHelper.GetCurrentAppVersion();
                                    MainThread.BeginInvokeOnMainThread(() =>
                                    {
                                        var platform = DependencyService.Get<MethodExt>();
                                        platform?.ShowToast($"새 버전(v{res.VarVersion:0.##})이 있습니다. Google Play 업데이트 페이지로 이동합니다. (현재 v{myVersion:0.##})");
                                        _ = AppUpdateHelper.OpenGooglePlayUpdatePageAsync();
                                    });
                                }



                                //계정 변환중이면 처리안한다.
                                if (User.isSwitching == true)
                                    return;

                                //구글 인증 성공하고 게임서버에 한번도 로그인을 하지않으면 로그인시도한다. (LOGIN_REQ, 서버가 토큰 검증)
                                if (!string.IsNullOrEmpty(User.Uid) && !string.IsNullOrEmpty(User.Token) && User.DBId < 0)
                                {
                                    if (CCA.Droid.MainActivity.activity?.IsGoogleTokenExpired() == true)
                                    {
                                        client.ClearSocket();
                                        CCA.Droid.MainActivity.activity.RefreshExpiredGoogleToken();
                                    }
                                    else
                                    {
                                        NetProcess.SendLogin(User.Uid, User.Token);
                                    }
                                }
                                else if (User.DBId < 0)
                                {
                                    client.ClearSocket();
                                }
                                else if (User.DBId >= 0)
                                {

                                    var machineid = DependencyService.Get<MethodExt>().MachineId();
                                    var machineName = DependencyService.Get<MethodExt>().MachineName();

                                    NetProcess.Recoonect(machineid, machineName, User.Token, User.DBId, User.EMail, User.Name);
                                }
                            }
                            break;
                        case (int)PROTOCOL.IdPktReconnectRes:
                            {
                                RECONNECT_RES res = new RECONNECT_RES();
                                res = RECONNECT_RES.Parser.ParseFrom(data.Data);
                                if (res.VarCode == ErrorCode.Success)
                                {
                                    lock (TargetPlayerId) TargetPlayerId.Clear();
                                    DirectServer.DropAll();
                                    UdpLink.DropAllSenders();

                                    reconnectFailures = 0;
                                    nextConnectAttempt = 0;
                                    User.LoginSuccess = true;
                                    User.ApplyPlan(res.VarIsPremium, res.VarMaxCameras, res.VarMaxStreamMinutes);
                                    var savedFcm = User.GetSavedFcmToken();
                                    if (!string.IsNullOrEmpty(savedFcm))
                                        SendRegisterPushToken(savedFcm);
                                    ErrorReporter.FlushPending();
                                    CCA.Droid.PlayBillingService.RestorePurchasesOnLogin();
                                    if (User.AutoStartCameraMode)
                                        MainThread.BeginInvokeOnMainThread(() => { _ = MainPage.StartCameraStandbyModeAsync(); });
                                }
                                else if (res.VarCode == ErrorCode.DataBaseError)
                                {
                                    // 일시적 DB 오류 시 저장된 세션을 유지한 채 재시도
                                    ErrorReporter.Report("Reconnect", $"RECONNECT_RES failed: {res.VarCode} (DBId={User.DBId})");
                                    client.ClearSocket();
                                }
                                else
                                {
                                    ErrorReporter.Report("Reconnect", $"RECONNECT_RES failed: {res.VarCode} (DBId={User.DBId})");
                                    bool guest = User.IsGuest;
                                    IsActivate = false;
                                    User.ClearSavedSession();
                                    client.ClearSocket();
                                    if (guest)
                                        CCA.Droid.MainActivity.activity?.RestartGuestAfterSessionInvalid();
                                    else
                                        CCA.Droid.MainActivity.activity?.StartInteractiveSignInAfterSessionInvalid();
                                }
                            }
                            break;
                        case (int)PROTOCOL.IdPktLoginRes:
                            {
                                LOGIN_RES res = new LOGIN_RES();
                                res = LOGIN_RES.Parser.ParseFrom(data.Data);


                                if (res.VarCode == ErrorCode.Success)
                                {

                                    MainThread.BeginInvokeOnMainThread(() =>
                                    {
                                        DependencyService.Get<MethodExt>().ShowToast(User.IsGuest ? "게스트로 로그인했습니다." : "로그인 하셨습니다.");

                                        if (PopupNavigation.Instance.PopupStack.All(p => p is not TutorialPage))
                                            _ = PopupNavigation.Instance.PopAllAsync();
                                    });

                                    reconnectFailures = 0;
                                    nextConnectAttempt = 0;
                                    User.LoginSuccess = true;

                                    User.DBId = res.VarIndex;
                                    if (!string.IsNullOrEmpty(res.VarEmail))
                                        User.EMail = res.VarEmail;
                                    if (!string.IsNullOrEmpty(res.VarName))
                                        User.Name = res.VarName;
                                    if (!string.IsNullOrEmpty(res.VarToken))
                                        User.Token = res.VarToken;
                                    User.ApplyPlan(res.VarIsPremium, res.VarMaxCameras, res.VarMaxStreamMinutes);
                                    User.SaveSession();
                                    var savedFcm = User.GetSavedFcmToken();
                                    if (!string.IsNullOrEmpty(savedFcm))
                                        SendRegisterPushToken(savedFcm);
                                    ErrorReporter.FlushPending();
                                    CCA.Droid.PlayBillingService.RestorePurchasesOnLogin();
                                    if (User.AutoStartCameraMode)
                                        MainThread.BeginInvokeOnMainThread(() => { _ = MainPage.StartCameraStandbyModeAsync(); });

                                    lock (TargetPlayerId) TargetPlayerId.Clear();
                                    DirectServer.DropAll();
                                    UdpLink.DropAllSenders();

                                   
                                }   
                                else
                                {
                                    ErrorReporter.Report("Login", $"LOGIN_RES failed: {res.VarCode} (email={User.EMail})");
                                    Mpeg2Stream = new ConcurrentQueue<StreamWrapper>();
                                    User.LoginSuccess = false;
                                    client.ClearSocket();
                                    if (User.IsGuest)
                                    {
                                        // 거절이면 멈추고, 일시적인 오류면 그대로 두어 다시 접속하게 한다.
                                        if (res.VarCode == ErrorCode.LoginFailed)
                                        {
                                            IsActivate = false;
                                            User.ClearSavedSession();
                                            DependencyService.Get<MethodExt>().ShowToast("서버가 게스트 로그인을 받아 주지 않았습니다. Google로 로그인해 주세요.");
                                        }
                                    }
                                    else if (res.VarCode == ErrorCode.LoginFailed ||
                                        CCA.Droid.MainActivity.activity?.IsGoogleTokenExpired() == true)
                                    {
                                        CCA.Droid.MainActivity.activity?.RefreshExpiredGoogleToken();
                                    }
                                }

                            }
                            break;
                        case (int)PROTOCOL.IdPktRoomListRes:
                            {

                                ROOM_LIST_RES res = new ROOM_LIST_RES();
                                res = ROOM_LIST_RES.Parser.ParseFrom(data.Data);

                            }
                            break;
                        case (int)PROTOCOL.IdPktNoticeRes:
                            {

                                NOTICE_RES res = new NOTICE_RES();
                                res = NOTICE_RES.Parser.ParseFrom(data.Data);

                                MainThread.BeginInvokeOnMainThread(() =>
                                {
                                    var page = new NoticePage();
                                    page.LoadList(res);
                                    PopupNavigation.Instance.PushAsync(page);


                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktRegCameraRes:
                            {

                                REG_CAMERA_RES res = new REG_CAMERA_RES();
                                res = REG_CAMERA_RES.Parser.ParseFrom(data.Data);

                                MainThread.BeginInvokeOnMainThread(() =>
                                {
                                    if (res.VarCode == ErrorCode.Success)
                                    {
                                        DependencyService.Get<MethodExt>().ShowToast("카메라 등록에 성공했습니다.");
                                    }
                                    else if (res.VarCode == ErrorCode.CameraLimitExceeded)
                                    {
                                        string msg = User.IsPremium
                                            ? $"프리미엄 플랜은 최대 {User.MaxCameras}대까지 카메라를 등록할 수 있습니다."
                                            : $"무료 플랜은 카메라 {User.MaxCameras}대까지 등록 가능합니다. 프리미엄으로 업그레이드하면 최대 {SubscriptionPlan.PremiumMaxCameras}대까지 등록할 수 있습니다.";
                                        DependencyService.Get<MethodExt>().ShowToast(msg);
                                        if (!User.IsPremium)
                                            _ = PopupNavigation.Instance.PushAsync(new PremiumPage());
                                    }
                                    else
                                    {
                                        DependencyService.Get<MethodExt>().ShowToast("카메라 등록에 실패했습니다.");
                                    }
                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktVerifyPurchaseRes:
                            {
                                VERIFY_PURCHASE_RES res = VERIFY_PURCHASE_RES.Parser.ParseFrom(data.Data);

                                MainThread.BeginInvokeOnMainThread(() =>
                                {
                                    if (res.VarCode == ErrorCode.Success)
                                    {
                                        bool wasPremium = User.IsPremium;
                                        User.ApplyPlan(res.VarIsPremium, res.VarMaxCameras, res.VarMaxStreamMinutes);
                                        if (User.IsPremium)
                                            DependencyService.Get<MethodExt>().ShowToast("프리미엄 플랜이 활성화되었습니다.");
                                        else if (wasPremium)
                                            DependencyService.Get<MethodExt>().ShowToast("구독이 만료되거나 해지되어 무료 플랜으로 전환되었습니다.");
                                    }
                                    else
                                    {
                                        DependencyService.Get<MethodExt>().ShowToast("구독 결제 검증에 실패했습니다.");
                                    }
                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktCameraListRes:
                            {

                                CAMERA_LIST_RES res = new CAMERA_LIST_RES();
                                res = CAMERA_LIST_RES.Parser.ParseFrom(data.Data);

                                if (res.VarCode == ErrorCode.Success)
                                {
                                    bool expired = res.HasVarSubscriptionExpired && res.VarSubscriptionExpired;
                                    int totalCount = res.HasVarTotalCameraCount ? res.VarTotalCameraCount : res.VarCamera.Count;

                                    if (res.HasVarIsPremium)
                                    {
                                        bool isPrem = res.VarIsPremium;
                                        int maxCams = res.HasVarMaxCameras ? res.VarMaxCameras : (isPrem ? SubscriptionPlan.PremiumMaxCameras : SubscriptionPlan.FreeMaxCameras);
                                        int maxMins = res.HasVarMaxStreamMinutes ? res.VarMaxStreamMinutes : (isPrem ? SubscriptionPlan.PremiumMaxStreamMinutes : SubscriptionPlan.FreeMaxStreamMinutes);
                                        MainThread.BeginInvokeOnMainThread(() => User.ApplyPlan(isPrem, maxCams, maxMins));
                                    }

                                    if (expired)
                                    {
                                        string noticeBody = totalCount > 1
                                            ? $"구독 결제가 만료되어 카메라 {totalCount}대 중 1대만 표시됩니다. 프리미엄 구독을 갱신해 주세요."
                                            : "구독 결제가 만료되어 무료 플랜(카메라 1대)으로 전환되었습니다. 프리미엄 구독을 갱신해 주세요.";
                                        MainThread.BeginInvokeOnMainThread(() =>
                                        {
                                            var platform = DependencyService.Get<MethodExt>();
                                            platform?.ShowAlertNotification("CCA 구독 결제 만료", noticeBody);
                                            platform?.ShowToast(noticeBody);
                                        });
                                    }

                                    _ = PopupNavigation.Instance.ReplaceAllAsync(() => new CameraListPage(res.VarCamera, expired, totalCount));
                                }
                                else
                                {
                                    _ = PopupNavigation.Instance.PopAllAsync();
                                }
                            }
                            break;
                        case (int)PROTOCOL.IdPktMailListRes:
                            {

                                MAIL_LIST_RES res = new MAIL_LIST_RES();
                                res = MAIL_LIST_RES.Parser.ParseFrom(data.Data);

                            
                            }
                            break;
                        case (int)PROTOCOL.IdPktPrayMessageRes:
                            {

                               
                            }
                            break;
                        case (int)PROTOCOL.IdPktCameraWakeUpRes:
                            {
                                CAMERA_WAKE_UP_RES res = new CAMERA_WAKE_UP_RES();
                                res = CAMERA_WAKE_UP_RES.Parser.ParseFrom(data.Data);

                                var machineid = DependencyService.Get<MethodExt>().MachineId();

                                if (res.VarMachineId == machineid)
                                {

                                    lock (TargetPlayerId) { if (!TargetPlayerId.Contains(res.VarToPlayerId)) TargetPlayerId.Add(res.VarToPlayerId); }

                                    // 이 시청자의 다이렉트 접속 및 E2EE 세션 키 등록 (HUB 가 준 일회용 키)
                                    MediaSessionKeys.SetCameraKey(res.VarToPlayerId, res.VarDirectKey);
                                    DirectServer.Start();
                                    DirectServer.AllowKey(res.VarDirectKey, res.VarToPlayerId);
                                    // UDP Front 중계 등록 (시청자가 UDP 로 받을 수 있다고 확인하면 그때부터 암호화 UDP 로 보냄)
                                    UdpLink.StartSender(res.VarUdpToken, res.VarToPlayerId, res.VarFrontUdpIp, res.VarFrontUdpPort, res.VarDirectKey);
                                    // 새 시청자(릴레이로 시작)가 다음 주기 키프레임(3초)까지 기다리지 않게
                                    DirectServer.KeyFrameNeeded?.Invoke();

                                    _ = PopupNavigation.Instance.ShowOnceAsync<CameraPage>();
                                }
                                else
                                {
                                    // 카메라 E2EE 세션 키 저장 + 다이렉트 접속 시도 (백그라운드)
                                    MediaSessionKeys.SetViewerKey(res.VarDirectKey);
                                    DirectViewer.Connect(res);
                                    // UDP Front 중계도 같이 준비 (다이렉트가 안 되면 카메라가 UDP 로, 그것도 안 되면 HUB 릴레이)
                                    UdpLink.StartViewer(res.VarUdpToken, res.VarFrontUdpIp, res.VarFrontUdpPort, res.VarDirectKey);

                                    MainThread.BeginInvokeOnMainThread(() =>
                                    {
                                        PopupNavigation.Instance.PushAsync(new CameraViewer(res.VarMachineId, res.VarToPlayerId));
                                    });
                                }
                            }
                            break;

                        case (int)PROTOCOL.IdPktStopStreamRes:
                            {
                                STOP_STREAM_RES res = new STOP_STREAM_RES();
                                res = STOP_STREAM_RES.Parser.ParseFrom(data.Data);

                                lock (TargetPlayerId) TargetPlayerId.Remove(res.VarToPlayerId);
                                MediaSessionKeys.RemoveCameraKey(res.VarToPlayerId);
                                DirectServer.Drop(res.VarToPlayerId);
                                UdpLink.DropSender(res.VarToPlayerId);

                            }
                            break;

                        case (int)PROTOCOL.IdPktCreateRoomRes:
                            {
                                CREATE_ROOM_RES res = new CREATE_ROOM_RES();
                                res = CREATE_ROOM_RES.Parser.ParseFrom(data.Data);

                                if (res.VarCode != ErrorCode.Success)
                                    break;

                                MainThread.BeginInvokeOnMainThread(() =>
                                {

                                    User.RoomIdList.Add(res.VarRoomId);
                                });

                            }
                            break;
                        case (int)PROTOCOL.IdPktEnterRoomRes:
                            {
                                ENTER_ROOM_RES res = new ENTER_ROOM_RES();
                                res = ENTER_ROOM_RES.Parser.ParseFrom(data.Data);
                                
                                if (res.VarCode != ErrorCode.DuplicateEnterRoom && res.VarCode != ErrorCode.Success)
                                    break;
                            }
                            break;
                        case (int)PROTOCOL.IdPktRoomPassThroughRes:
                            {
                                ROOM_PASS_THROUGH_RES res = new ROOM_PASS_THROUGH_RES();
                                res = ROOM_PASS_THROUGH_RES.Parser.ParseFrom(data.Data);
                            }
                            break;
                        case (int)PROTOCOL.IdPktLeaveRoomRes:
                            {
                                LEAVE_ROOM_RES res = new LEAVE_ROOM_RES();
                                res = LEAVE_ROOM_RES.Parser.ParseFrom(data.Data);


                            }
                            break;

                        case (int)PROTOCOL.IdPktMpeg2TsMessageRes:
                            {
                                MPEG2TS_MESSAGE_RES res = new MPEG2TS_MESSAGE_RES();
                                res = MPEG2TS_MESSAGE_RES.Parser.ParseFrom(data.Data);

                                foreach (var msg in res.VarMessage)
                                {
                                    StreamWrapper wra = new StreamWrapper();
                                    wra.stream = new MemoryStream(msg.ToByteArray());
                                    wra.type = res.VarType;
                                    Mpeg2Stream.Enqueue(wra);
                                }

                            }
                            break;
                        case (int)PROTOCOL.IdPktNewUserInRoomNty:
                            {
                                NEW_USER_IN_ROOM_NTY res = new NEW_USER_IN_ROOM_NTY();
                                res = NEW_USER_IN_ROOM_NTY.Parser.ParseFrom(data.Data);



                            }
                            break;

                        case (int)PROTOCOL.IdPktMachineStatusRes:
                            {
                                MACHINE_STATUS_RES res = new MACHINE_STATUS_RES();
                                res = MACHINE_STATUS_RES.Parser.ParseFrom(data.Data);

                                MainThread.BeginInvokeOnMainThread(() =>
                                {
                                    if (PopupNavigation.Instance.PopupStack.Count > 0)
                                    {
                                        for (int i = 0; i < PopupNavigation.Instance.PopupStack.Count; i++)
                                        {
                                            if (PopupNavigation.Instance.PopupStack[i].GetType() == typeof(CameraViewer))
                                            {
                                                var page = PopupNavigation.Instance.PopupStack[i];

                                                CameraViewer camera_view = (CameraViewer)page;
                                                camera_view.TargetBatteryLevel = res.VarBattery.ToString();
                                                break;
                                            }
                                        }
                                    }
                                });
                            }
                            break;


                        case (int)PROTOCOL.IdPktCameraControlRes:
                            {
                                CAMERA_CONTROL_RES res = new CAMERA_CONTROL_RES();
                                res = CAMERA_CONTROL_RES.Parser.ParseFrom(data.Data);

                                var machineid = DependencyService.Get<MethodExt>().MachineId();

                                if (res.VarMachineId != machineid)
                                    break;

                                MainThread.BeginInvokeOnMainThread(() =>
                                {
                                    if (PopupNavigation.Instance.PopupStack.Count > 0)
                                    {
                                        if (PopupNavigation.Instance.PopupStack[0].GetType() == typeof(CameraPage))
                                        {
                                            var page = PopupNavigation.Instance.PopupStack[0];

                                            CameraPage camera_page = (CameraPage)page;
                                  
                                            switch (res.VarType)
                                            {
                                                case CameraControlType.SwitchCamera:
                                                    camera_page.ControlCamera("switch_camera");
                                                    break;
                                                case CameraControlType.Flash:
                                                    camera_page.ControlCamera("Flash");
                                                    break;
                                                case CameraControlType.Mic:
                                                    camera_page.ControlCamera("MIC");
                                                    break;
                                                case CameraControlType.QualityUp:
                                                    camera_page.ControlCamera("quality_up");
                                                    break;
                                                case CameraControlType.QualityDown:
                                                    camera_page.ControlCamera("quality_down");
                                                    break;
                                                case CameraControlType.NightMode:
                                                    camera_page.ControlCamera("NIGHT");
                                                    break;
                                            }

                                        }
                                    }
                                });
                            }
                            break;
                    }
                }
                catch (Exception ex)
                {
                    ErrorReporter.Report("NetLoop", ex, $"protocol={data?.Protocol}");
                    DependencyService.Get<MethodExt>().Notification(ex.StackTrace?.ToString() ?? ex.Message);
                }

                data = null;
            }


            data = null;
        }

        static public bool SendVersion()
        {
            var payload = new VERSION_REQ().ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktVersionReq, payload, payload.Length);
        }


        static public void SendMachineStatus(int battery)
        {

            if (client == null || client.socket == null || client.socket.Connected == false)
                return;
            {
                MACHINE_STATUS_REQ message = new MACHINE_STATUS_REQ();
           
                foreach (var playerid in TargetPlayerId)
                {
                    message.VarToPlayerId.Add(playerid);
                };

                message.VarBattery = battery;

                client.WritePacket((int)PROTOCOL.IdPktMachineStatusReq, message.ToByteArray(), message.ToByteArray().Length);

            }

        }

        static public void SendRoomMPEG2TSMessage(System.IO.MemoryStream stream, int type)
        {

            if (client == null || client.socket == null || client.socket.Connected == false)
                return;
            {
                MPEG2TS_MESSAGE_REQ message = new MPEG2TS_MESSAGE_REQ();
                message.VarRoomNumber = User.CurrentChatViewNumber;
                message.VarType = type;
                message.VarMessage.Add(ByteString.CopyFrom(stream.ToArray()));

                client.WritePacket((int)PROTOCOL.IdPktMpeg2TsMessageReq, message.ToByteArray(), message.ToByteArray().Length);

            }

        }

        static public void SendStopStream(long toPlayerId = 0)
        {

            if (client == null || client.socket == null || client.socket.Connected == false)
                return;
            {
                STOP_STREAM_REQ message = new STOP_STREAM_REQ();
                message.VarToPlayerId = toPlayerId;
              

                client.WritePacket((int)PROTOCOL.IdPktStopStreamReq, message.ToByteArray(), message.ToByteArray().Length);
            }
        }

        // 카메라 기능은 안드로이드만 있으므로 다이렉트 대기 포트도 안드로이드만 알린다 (0 = 다이렉트 미지원 → 시청자는 릴레이만)
        static int DirectPortToReport()
        {
            return DeviceInfo.Platform == DevicePlatform.Android ? DirectServer.Port : 0;
        }

        // HUB 채널(앱) 지정. LOGIN_REQ / RECONNECT_REQ 바로 앞에 보내며 응답은 기다리지 않는다.
        static bool SendChannelEnter()
        {
            return Packet.Send(new CHANNEL_ENTER_REQ { VarChannelId = (int)CHANNEL_ID.ChannelCca });
        }

        static public void SendLogin(string uid,string token)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            // LOGIN_REQ: HUB가 구글 id_token 을 검증하고 구글 계정(sub) 기준 고정 DB INDEX 로 로그인
            //  → 같은 구글 계정이면 어느 기기든 같은 INDEX = 등록 카메라 공유
            //  게스트는 token 이 GuestDevice.LoginToken 이고, HUB가 기기 ID + 기기 키로 계정을 찾는다
            if (string.IsNullOrEmpty(uid) || string.IsNullOrEmpty(token) || User.LoginSuccess == true)
                return;

            var machineid = DependencyService.Get<MethodExt>().MachineId();
            string Model = DeviceInfo.Model;

            if (!SendChannelEnter())
                return;

            var data = new LOGIN_REQ
            {
                VarUid = uid,
                VarToken = token,
                VarCamName = Model,
                VarMachineId = machineid,
                VarIp = client.LocalIp(),
                VarDirectPort = DirectPortToReport()
            };
            using (MemoryStream stream = new MemoryStream())
            {
                data.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktLoginReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendRoomList()
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            var data = new ROOM_LIST_REQ
            {

            };
            using (MemoryStream stream = new MemoryStream())
            {
                data.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktRoomListReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendMakePray(string Content)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            PRAY_MESSAGE_REG_REQ person = new PRAY_MESSAGE_REG_REQ
            {
                VarMessage = Content,
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktPrayMessageRegReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendPrayList()
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            var data = new PRAY_MESSAGE_REQ
            {

            };
            using (MemoryStream stream = new MemoryStream())
            {
                data.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktPrayMessageReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        public static event Action<RENAME_CAMERA_RES> CameraRenamed;
        public static event Action<SHARE_CAMERA_RES> CameraShared;
        public static event Action<UNSHARE_CAMERA_RES> CameraUnshared;
        public static event Action<SHARE_LIST_RES> ShareListReceived;

        internal static void NotifyCameraRenamed(RENAME_CAMERA_RES res) => CameraRenamed?.Invoke(res);
        internal static void NotifyCameraShared(SHARE_CAMERA_RES res) => CameraShared?.Invoke(res);
        internal static void NotifyCameraUnshared(UNSHARE_CAMERA_RES res) => CameraUnshared?.Invoke(res);
        internal static void NotifyShareListReceived(SHARE_LIST_RES res) => ShareListReceived?.Invoke(res);

        static public bool SendRenameCamera(string machineId, string newName)
        {
            if (string.IsNullOrWhiteSpace(machineId) || string.IsNullOrWhiteSpace(newName) ||
                client == null || client.socket == null || client.socket.Connected == false)
                return false;

            var msg = new RENAME_CAMERA_REQ { VarMachineId = machineId, VarCamName = newName.Trim() };
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktRenameCameraReq, bytes, bytes.Length);
        }

        static public bool SendShareCamera(string machineId, string guestEmail, bool canControl)
        {
            if (string.IsNullOrWhiteSpace(machineId) || string.IsNullOrWhiteSpace(guestEmail) ||
                client == null || client.socket == null || client.socket.Connected == false)
                return false;

            var msg = new SHARE_CAMERA_REQ
            {
                VarMachineId = machineId,
                VarGuestEmail = guestEmail.Trim(),
                VarCanControl = canControl,
            };
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktShareCameraReq, bytes, bytes.Length);
        }

        static public bool SendUnshareCamera(string machineId, string guestEmail)
        {
            if (string.IsNullOrWhiteSpace(machineId) ||
                client == null || client.socket == null || client.socket.Connected == false)
                return false;

            var msg = new UNSHARE_CAMERA_REQ
            {
                VarMachineId = machineId,
                VarGuestEmail = guestEmail?.Trim() ?? "",
            };
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktUnshareCameraReq, bytes, bytes.Length);
        }

        static public bool SendShareList(string machineId)
        {
            if (string.IsNullOrWhiteSpace(machineId) ||
                client == null || client.socket == null || client.socket.Connected == false)
                return false;

            var msg = new SHARE_LIST_REQ { VarMachineId = machineId };
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktShareListReq, bytes, bytes.Length);
        }

        public static event Action<ErrorCode> DeleteAccountCompleted;

        internal static void NotifyDeleteAccountResult(ErrorCode code)
        {
            DeleteAccountCompleted?.Invoke(code);
        }

        static public bool SendDeleteAccount()
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return false;

            var msg = new DELETE_ACCOUNT_REQ();
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktDeleteAccountReq, bytes, bytes.Length);
        }

        static public bool SendVerifyPurchase(string packageName, string purchaseId, string purchaseToken)
        {
            if (string.IsNullOrWhiteSpace(packageName) ||
                string.IsNullOrWhiteSpace(purchaseId) ||
                string.IsNullOrWhiteSpace(purchaseToken) ||
                client == null || client.socket == null || client.socket.Connected == false)
                return false;

            var msg = new VERIFY_PURCHASE_REQ
            {
                VarPackageName = packageName,
                VarPurchaseId = purchaseId,
                VarToken = purchaseToken,
            };
            byte[] bytes = msg.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktVerifyPurchaseReq, bytes, bytes.Length);
        }

        static public bool SendQNS(string msg)
        {
            if (string.IsNullOrWhiteSpace(msg) || client == null || client.socket == null || client.socket.Connected == false)
                return false;

            QNA_REQ message = new QNA_REQ
            {
                VarMessage = ErrorReporter.TruncateForServer(msg),
            };
            byte[] bytes = message.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktQnaReq, bytes, bytes.Length);
        }

        static public void SendRegCamera(string camName, string machineid)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            REG_CAMERA_REQ message = new REG_CAMERA_REQ
            {
                VarCamName = camName,
                VarMachineId = machineid

            };
            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktRegCameraReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendDelCamera(string machineid)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            DEL_CAMERA_REQ message = new DEL_CAMERA_REQ
            {
                VarMachineId = machineid

            };
            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktDelCameraReq, stream.ToArray(), stream.ToArray().Length);
            }
        }


        static public void SendWakeUpCamera(long playerId,string machineid)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            CAMERA_WAKE_UP_REQ message = new CAMERA_WAKE_UP_REQ
            {
               VarType = 0,
               VarRoomNumber = 0,
               VarToPlayerId = playerId,
               VarMachineId = machineid,

            };
            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktCameraWakeUpReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendReqCameraList()
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;


            CAMERA_LIST_REQ message = new CAMERA_LIST_REQ
            {
               

            };
            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktCameraListReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendMakeRoom(string Name)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            CREATE_ROOM_REQ person = new CREATE_ROOM_REQ
            {
                VarName = Name,
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktCreateRoomReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendEnterRoom(int id)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            ENTER_ROOM_REQ person = new ENTER_ROOM_REQ
            {
                VarRoomNumber = id,
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktEnterRoomReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendNOTICE()
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            NOTICE_REQ person = new NOTICE_REQ
            {
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktNoticeReq, stream.ToArray(), stream.ToArray().Length);
            }
        }
        static public void SendMailList()
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            MAIL_LIST_REQ person = new MAIL_LIST_REQ
            {
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktMailListReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendLeaveRoom(int id)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            LEAVE_ROOM_REQ person = new LEAVE_ROOM_REQ
            {
                VarId = 1, // Required legacy protocol field. HUB identifies the user by session.
                VarRoomNumber = id
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktLeaveRoomReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendRoomMessage(string msg)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            // var bytearray = System.Text.Encoding.GetEncoding(949).GetBytes(msg);

            // var bytearray = System.Text.Encoding.UTF8.GetBytes(msg);

            ROOM_PASS_THROUGH_REQ message = new ROOM_PASS_THROUGH_REQ
            {
                VarMessage = msg,
                VarMessageInt = 0,
                VarRoomNumber = User.CurrentChatViewNumber,
                VarTime = DateTime.Now.ToString("MM/dd/yyyy H:mm")
            };

            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktRoomPassThroughReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void Recoonect(string machineId,string machineName,string token,Int64 Index,string email,string name)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            // var bytearray = System.Text.Encoding.GetEncoding(949).GetBytes(msg);

            // var bytearray = System.Text.Encoding.UTF8.GetBytes(msg);

            if (!SendChannelEnter())
                return;

            RECONNECT_REQ message = new RECONNECT_REQ
            {
                VarMachineId = machineId ?? "",
                VarMachineName = machineName ?? "",
                VarEmail = email ?? "",
                VarIndex = Index,
                VarToken = token ?? "",
                VarName = name ?? "",
                VarIp = client.LocalIp() ?? "",
                VarDirectPort = DirectPortToReport()
            };

            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktReconnectReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        static public void SendCameraControl(string machin_id, Int64 player_id,CameraControlType type)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            // var bytearray = System.Text.Encoding.GetEncoding(949).GetBytes(msg);

            // var bytearray = System.Text.Encoding.UTF8.GetBytes(msg);

            CAMERA_CONTROL_REQ message = new CAMERA_CONTROL_REQ
            {
                VarType = type,
                VarPlayerId = player_id,
                VarMachineId = machin_id,
            };

            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktCameraControlReq, stream.ToArray(), stream.ToArray().Length);
            }
        }
    }
}

