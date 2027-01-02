using Google.Protobuf;
using System;
using System.IO;
using System.Text;
using System.Net;
using System.Threading;
using System.Collections.Concurrent;
using System.Collections.Generic;
using Microsoft.Maui.Controls;
using System.Linq;
using Antioch.View;
using static Antioch.MainChatView;
using DependencyHelper;

namespace Antioch
{
    public static class NetProcess
    {
        public static readonly Client client = new();
        public const string ServerHost = "blessnhs.iptime.org";
        public const int ServerPort = 20000;
        public const int ServerUdpPort = ServerPort + 1;
        public static string ServerIp => (client.socket?.RemoteEndPoint as IPEndPoint)?.Address.ToString();

        private sealed record GoogleLogin(string Subject, string Token, long Expires, string PictureUri);
        private static GoogleLogin googleLogin;
        private static GoogleLogin sentGoogleLogin;
        private static System.Net.Sockets.Socket loginSocket;
        private static System.Net.Sockets.Socket readySocket;
        private static long handshakeDeadline;

        public static void QueueGoogleLogin(string subject, string token, long expires, string pictureUri) =>
            Volatile.Write(ref googleLogin, new GoogleLogin(subject, token, expires, pictureUri));

        // 게스트도 같은 길로 로그인한다. 토큰 자리에 기기 키를 보내면 HUB 가 기기 ID 와 함께 계정을 찾는다.
        public static void QueueGuestLogin() =>
            QueueGoogleLogin(GuestDevice.Uid, GuestDevice.LoginToken, long.MaxValue, null);

        private static void TrySendGoogleLogin()
        {
            var login = Volatile.Read(ref googleLogin);
            var socket = client.socket;
            if (login == null || socket == null || !ReferenceEquals(socket, readySocket) || User.LoginSuccess)
                return;

            if (login.Expires <= DateTimeOffset.UtcNow.ToUnixTimeSeconds())
            {
                if (Interlocked.CompareExchange(ref googleLogin, null, login) == login)
                    MainThread.BeginInvokeOnMainThread(() =>
                        ((MainPage)Application.Current.Windows[0].Page).setting.UpdateLoginState("로그인 요청이 만료됐습니다. 다시 시도해 주세요."));
                return;
            }

            if (ReferenceEquals(socket, loginSocket) && ReferenceEquals(login, sentGoogleLogin))
                return;

            // HUB 채널(앱) 지정. LOGIN_REQ 바로 앞에 보내며 응답은 기다리지 않는다.
            if (!SendChannelPacket(CHANNEL_PROTOCOL.IdPktChannelEnterReq,
                new CHANNEL_ENTER_REQ { VarChannelId = (int)CHANNEL_ID.ChannelGwpm }))
                return;

            var data = new LOGIN_REQ
            {
                VarUid = login.Subject,
                VarToken = login.Token,
                VarCamName = DeviceInfo.Model,
                VarMachineId = login.Subject == GuestDevice.Uid ? GuestDevice.MachineId : InstallationId,
                VarIp = (socket.LocalEndPoint as IPEndPoint)?.Address.ToString() ?? "",
#if ANDROID
                VarDirectPort = DirectServer.Port
#else
                VarDirectPort = 0
#endif
            };
            byte[] payload = data.ToByteArray();
            if (client.WritePacket((int)data.Id, payload, payload.Length))
            {
                handshakeDeadline = Environment.TickCount64 + 30_000;
                loginSocket = socket;
                sentGoogleLogin = login;
            }
        }

        private static bool SendChannelPacket(CHANNEL_PROTOCOL id, IMessage message)
        {
            if (client?.socket?.Connected != true)
                return false;

            byte[] payload = message.ToByteArray();
            return client.WritePacket((int)id, payload, payload.Length);
        }

        // GWPM 채널의 접속 유저 목록 / 이름 검색 (한 번에 최대 50명). 응답 이벤트는 메인 스레드에서 호출된다.
        public static event Action<CHANNEL_USER_LIST_RES> ChannelUserListReceived;
        public static event Action<CHANNEL_USER_SEARCH_RES> ChannelUserSearchReceived;

        public static void SendChannelUserList(int offset = 0) =>
            SendChannelPacket(CHANNEL_PROTOCOL.IdPktChannelUserListReq, new CHANNEL_USER_LIST_REQ { VarOffset = offset });

        public static void SendChannelUserSearch(string keyword) =>
            SendChannelPacket(CHANNEL_PROTOCOL.IdPktChannelUserSearchReq, new CHANNEL_USER_SEARCH_REQ { VarKeyword = keyword ?? "" });

        private static string InstallationId
        {
            get
            {
                const string key = "HubInstallationId";
                var id = Preferences.Default.Get(key, "");
                if (string.IsNullOrEmpty(id))
                {
                    id = Guid.NewGuid().ToString("N");
                    Preferences.Default.Set(key, id);
                }
                return id;
            }
        }

        public static string GetIPAddress(string hostname)
        {
            IPHostEntry host;
            host = Dns.GetHostEntry(hostname);

            foreach (IPAddress ip in host.AddressList)
            {
                if (ip.AddressFamily == System.Net.Sockets.AddressFamily.InterNetwork)
                {
                    //System.Diagnostics.Debug.WriteLine("LocalIPadress: " + ip);
                    return ip.ToString();
                }
            }
            return string.Empty;
        }

        private static DateTime check_time = new DateTime();

        private static DateTime notice_time = new DateTime();

        static public void start()
        {
            var socket = client.socket;
            if (socket?.Connected == true && Environment.TickCount64 >= handshakeDeadline &&
                (!ReferenceEquals(readySocket, socket) || (!User.LoginSuccess && ReferenceEquals(loginSocket, socket))))
            {
                loginSocket = null;
                client.Disconnect(socket);
            }

            if (check_time < DateTime.Now)
            {
                check_time = DateTime.Now.AddSeconds(5);
                if (client.socket?.Connected != true)
                {
                    client.StartClient(GetIPAddress(ServerHost), ServerPort);
                    handshakeDeadline = Environment.TickCount64 + 30_000;
                }


            }

            if (User.LoginSuccess && notice_time < DateTime.Now)
            {

                SendMailList();

                SendAlaram();

                SendRoomList();

                notice_time = DateTime.Now.AddSeconds(10);
            }
        }



        static public void Loop()
        {

            if (client.socket == null || client.socket.Connected == false)
                return;

            TrySendGoogleLogin();
            CompletePacket data;
            if (client.PacketQueue.TryDequeue(out data) == true)
            {
                try
                {
                    switch (data.Protocol)
                    {
                        case (int)PROTOCOL.IdPktVersionRes:
                            {
                                VERSION_RES res = new VERSION_RES();
                                res = VERSION_RES.Parser.ParseFrom(data.Data);

                                var currentVersion = VersionTracking.CurrentVersion;

                                double myversion;
                                if(double.TryParse(currentVersion,out myversion) == false)
                                {
                                }

                                const Double Eps = 0.000000000000001;

                                User.Version = res.VarVersion;

                                if (Math.Abs(res.VarVersion - myversion) > Eps)
                                {
                                    //첫 검수라 임시 주석 2번째 패치 부터는 활성화
                                    if (Device.RuntimePlatform == Device.Android && User.OnceVersionNotify == false)
                                    {
                                        Device.BeginInvokeOnMainThread(() =>
                                        {
                                            User.OnceVersionNotify = true;
                                            DependencyService.Get<Toast>()?.Notification("New Version Updated");
                                        });
                                    }
                                }


                                readySocket = client.socket;
                                TrySendGoogleLogin();
                            }
                            break;
                        case (int)PROTOCOL.IdPktLoginRes:
                            {
                                LOGIN_RES res = new LOGIN_RES();
                                res = LOGIN_RES.Parser.ParseFrom(data.Data);

                                var mainpage = (MainPage)Application.Current.MainPage;

                                if (res.VarCode == ErrorCode.Success)
                                {

                                    User.PlayerId = res.HasVarPlayerId ? res.VarPlayerId : null;
                                    User.LoginSuccess = true;
                                    User.IsGuest = sentGoogleLogin?.Subject == GuestDevice.Uid;
                                    User.IsPremium = res.VarIsPremium;
                                    User.CacheData.UserName = res.VarName;
                                    User.ProfilePictureUri = sentGoogleLogin?.PictureUri;

                                    Device.BeginInvokeOnMainThread(() =>
                                    {
                                        mainpage.setting.UpdateLoginState(null);

                                        var page = mainpage.CurrentView();
                                        var settingview = page as SettingView;

                                        if (settingview == null)
                                        {
                                            mainpage.LoadLobby();
                                        }
                                    });

                                }
                                else
                                {
                                    string refused = sentGoogleLogin?.Subject == GuestDevice.Uid
                                        ? "HUB에서 게스트 로그인을 승인하지 않았습니다."
                                        : "HUB에서 Google 로그인을 승인하지 않았습니다.";
                                    Device.BeginInvokeOnMainThread(() =>
                                    {
                                        mainpage.setting.UpdateLoginState(refused);
                                    });

                                    loginSocket = null;
                                    Interlocked.CompareExchange(ref googleLogin, null, sentGoogleLogin);
                                    sentGoogleLogin = null;
                                    User.PlayerId = null;
                                    User.LoginSuccess = false;
                                }
                            }
                            break;
                        case (int)CHANNEL_PROTOCOL.IdPktChannelUserListRes:
                            {
                                var res = CHANNEL_USER_LIST_RES.Parser.ParseFrom(data.Data);
                                MainThread.BeginInvokeOnMainThread(() => ChannelUserListReceived?.Invoke(res));
                            }
                            break;
                        case (int)CHANNEL_PROTOCOL.IdPktChannelUserSearchRes:
                            {
                                var res = CHANNEL_USER_SEARCH_RES.Parser.ParseFrom(data.Data);
                                MainThread.BeginInvokeOnMainThread(() => ChannelUserSearchReceived?.Invoke(res));
                            }
                            break;
                        case (int)PROTOCOL.IdPktRoomListRes:
                            {

                                ROOM_LIST_RES res = new ROOM_LIST_RES();
                                res = ROOM_LIST_RES.Parser.ParseFrom(data.Data);

                                Device.BeginInvokeOnMainThread(() =>
                                {
                                    var mainpage = (MainPage)Application.Current.MainPage;

                                    RoomsPageView roompage = mainpage.lobby.roompage as RoomsPageView;

                                    roompage?.LoadRoomList(res);
                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktNoticeRes:
                            {

                                NOTICE_RES res = new NOTICE_RES();
                                res = NOTICE_RES.Parser.ParseFrom(data.Data);

                                Device.BeginInvokeOnMainThread(() =>
                                {
                                    var mainpage = (MainPage)Application.Current.MainPage;

                                    mainpage.alarm.LoadList(res);
                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktMailListRes:
                            {

                                MAIL_LIST_RES res = new MAIL_LIST_RES();
                                res = MAIL_LIST_RES.Parser.ParseFrom(data.Data);

                                Device.BeginInvokeOnMainThread(() =>
                                {
                                    var mainpage = (MainPage)Application.Current.MainPage;

                                    mainpage.mail.LoadList(res);
                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktCreateRoomRes:
                            {
                                CREATE_ROOM_RES res = new CREATE_ROOM_RES();
                                res = CREATE_ROOM_RES.Parser.ParseFrom(data.Data);

                                if (res.VarCode != ErrorCode.Success)
                                    break;

                                Device.BeginInvokeOnMainThread(() =>
                                {

                                    var mainpage = (MainPage)Application.Current.MainPage;

                                    RoomsPageView roompage = mainpage.lobby.roompage as RoomsPageView;

                                    User.RoomIdList.Add(res.VarRoomId);

                                    {
                                        User.CurrentChatViewNumber = res.VarRoomId;
                                        var chatview = new MainChatView();
                                        mainpage.lobby.chatpage.Add(res.VarRoomId, chatview);
                                        MainChatView chatpage = chatview;

                                        mainpage.LoadView(chatpage);


                                    }


                                });

                            }
                            break;
                        case (int)PROTOCOL.IdPktEnterRoomRes:
                            {
                                ENTER_ROOM_RES res = new ENTER_ROOM_RES();
                                res = ENTER_ROOM_RES.Parser.ParseFrom(data.Data);

                                if (res.VarCode != ErrorCode.DuplicateEnterRoom && res.VarCode != ErrorCode.Success)
                                    break;

                                Device.BeginInvokeOnMainThread(() =>
                                {
                                    try
                                    {
                                        var mainpage = (MainPage)Application.Current.MainPage;

                                        RoomsPageView roompage = mainpage.lobby.roompage as RoomsPageView;

                                        User.RoomIdList.Add(res.VarRoomId);
                                        {
                                            User.CurrentChatViewNumber = res.VarRoomId;

                                            MainChatView outivew;

                                            mainpage.lobby.chatpage.TryGetValue(res.VarRoomId, out outivew);
                                            if (outivew == null) //없으면 새로 만들어서 넣는다.
                                            {
                                                var chatview = new MainChatView();
                                                mainpage.lobby.chatpage.Add(res.VarRoomId, chatview);
                                                mainpage.LoadView(chatview);

                                                foreach (var msg in res.VarMessages)
                                                {
                                                   chatview.ReceiveMessage(msg);
                                                }

                                                chatview.ScrollEnd();
                                            }
                                            else  //이미 존재하는 방이면 해당 방에 넣는다.
                                            {
                                                mainpage.LoadView(outivew);
                                                outivew.ScrollEnd();
                                            }
                                        }
                                    }
                                    catch (Exception e)
                                    {

                                    }
                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktRoomPassThroughRes:
                            {
                                ROOM_PASS_THROUGH_RES res = new ROOM_PASS_THROUGH_RES();
                                res = ROOM_PASS_THROUGH_RES.Parser.ParseFrom(data.Data);
                                if (RoomChatMedia.ReceiveVideoChunk(res))
                                    break;
                                Device.BeginInvokeOnMainThread(() =>
                                {
                                    var mainpage = (MainPage)Application.Current.MainPage;


                                    MainChatView outivew;

                                    mainpage.lobby.chatpage.TryGetValue(res.VarRoomNumber, out outivew);
                                    if (outivew == null)
                                        return;

                                    if (res.VarCode != ErrorCode.Success)
                                    {
                                        outivew.ReceiveMessage(string.IsNullOrEmpty(res.VideoId)
                                            ? "첨부 파일을 전송하지 못했습니다."
                                            : "동영상을 전송하지 못했습니다.", null, Message.type.Info);
                                        return;
                                    }

                                    foreach (var msg in res.VarMessages)
                                    {
                                        outivew.ReceiveMessage(msg);
                                    }

                                    outivew.ScrollEnd();
                                });
                            }
                            break;
                        case (int)PROTOCOL.IdPktLeaveRoomRes:
                            {
                                var res = LEAVE_ROOM_RES.Parser.ParseFrom(data.Data);
                                if (res.VarCode != ErrorCode.Success || !res.HasVarIndex)
                                    break;

                                Device.BeginInvokeOnMainThread(() =>
                                {
                                    var mainpage = (MainPage)Application.Current.MainPage;
                                    var lobby = mainpage.lobby;
                                    lobby.chatpage.TryGetValue(res.VarRoomNumber, out var chat);

                                    if (User.PlayerId == res.VarIndex)
                                    {
                                        User.RoomIdList.Remove(res.VarRoomNumber);
                                        lobby.chatpage.Remove(res.VarRoomNumber);

                                        if (User.CurrentChatViewNumber == res.VarRoomNumber)
                                        {
                                            User.CurrentChatViewNumber = 0;
#if ANDROID
                                            RoomCallPage.CloseActiveCall();
#endif
                                            if (chat != null && ReferenceEquals(mainpage.CurrentView(), chat))
                                                lobby.LoadRoomPageView();
                                        }
                                    }
                                    else if (User.PlayerId.HasValue && chat != null)
                                    {
                                        chat.RemoveParticipant(res.VarIndex, res.VarName);
                                        chat.ReceiveMessage($"{res.VarName}님이 나갔습니다.", res.VarName, Message.type.Info);
                                    }
                                });
                            }
                            break;

#if ANDROID
                        case (int)PROTOCOL.IdPktRoomCallState:
                            RoomCallPage.ReceiveState(ROOM_CALL_STATE.Parser.ParseFrom(data.Data));
                            break;
                        case (int)PROTOCOL.IdPktRoomAvRes:
                            RoomCallPage.ReceiveMedia(ROOM_AV_RES.Parser.ParseFrom(data.Data));
                            break;
                        case (int)PROTOCOL.IdPktCameraWakeUpRes:
                            RoomCallPage.ReceiveLink(CAMERA_WAKE_UP_RES.Parser.ParseFrom(data.Data));
                            break;
#endif
                        case (int)PROTOCOL.IdPktNewUserInRoomNty:
                            {
                                NEW_USER_IN_ROOM_NTY res = new NEW_USER_IN_ROOM_NTY();
                                res = NEW_USER_IN_ROOM_NTY.Parser.ParseFrom(data.Data);

                                var mainpage = (MainPage)Application.Current.MainPage;


                                Device.BeginInvokeOnMainThread(() =>
                                {
                                    MainChatView outivew;

                                    mainpage.lobby.chatpage.TryGetValue(res.VarRoomUser.VarRoomNumber, out outivew);
                                    if (outivew == null)
                                        return;

                                    outivew.UpdateParticipant(res.VarRoomUser);

                                    if (res.VarType == 1)
                                    {
                                        if (res.VarRoomUser.VarName != User.CacheData.UserName)
                                            outivew.ReceiveMessage($"{res.VarRoomUser.VarName}님이 들어왔습니다.",
                                            res.VarRoomUser.VarName, Message.type.Info);
                                    }

                                });
                            }
                            break;

                    }
                }
                catch (Exception ex)
                {
                    Console.Write(ex.ToString());
                }
            }
        }

        static public void SendVersion()
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            VERSION_REQ person = new VERSION_REQ
            {
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktVersionReq, stream.ToArray(), stream.ToArray().Length);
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

        static public void SendQNS(string msg)
        {
            if (client == null || client.socket == null || client.socket.Connected == false)
                return;

            var bytearray = System.Text.Encoding.UTF8.GetBytes(msg);

            QNA_REQ message = new QNA_REQ
            {
                VarMessage = msg,

            };
            using (MemoryStream stream = new MemoryStream())
            {
                message.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktQnaReq, stream.ToArray(), stream.ToArray().Length);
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

        static public void SendAlaram()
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
                VarId = 0,
                VarRoomNumber = id
            };
            using (MemoryStream stream = new MemoryStream())
            {
                person.WriteTo(stream);

                client.WritePacket((int)PROTOCOL.IdPktLeaveRoomReq, stream.ToArray(), stream.ToArray().Length);
            }
        }

        public static bool SendRoomMessage(string text, IReadOnlyList<byte[]> photos = null, int? room = null)
        {
            var message = NewRoomMessage(room ?? User.CurrentChatViewNumber, text);
            if (photos != null)
                foreach (var photo in photos)
                    message.PhotosJpeg.Add(ByteString.CopyFrom(photo));
            return WriteRoomMessage(message, allowCompression: photos == null);
        }

        public static bool SendRoomVideo(int room, string id, byte[] video)
        {
            for (int offset = 0; offset < video.Length; offset += RoomChatMedia.VideoChunkBytes)
            {
                var message = NewRoomMessage(room, "[동영상]");
                message.VideoId = id;
                message.VideoOffset = (uint)offset;
                message.VideoTotal = (uint)video.Length;
                int size = Math.Min(RoomChatMedia.VideoChunkBytes, video.Length - offset);
                message.VideoChunk = ByteString.CopyFrom(video, offset, size);
                if (!WriteRoomMessage(message, allowCompression: false))
                    return false;
            }
            return true;
        }

        public static bool FetchRoomVideo(int room, string id)
        {
            var message = NewRoomMessage(room, "");
            message.VideoId = id;
            message.FetchVideo = true;
            return WriteRoomMessage(message, allowCompression: false);
        }

        private static ROOM_PASS_THROUGH_REQ NewRoomMessage(int room, string text) => new()
        {
            VarMessage = text,
            VarMessageInt = 0,
            VarRoomNumber = room,
            VarTime = DateTime.Now.ToString("MM/dd/yyyy H:mm")
        };

        private static bool WriteRoomMessage(ROOM_PASS_THROUGH_REQ message, bool allowCompression)
        {
            if (message.VarRoomNumber <= 0 || client?.socket?.Connected != true)
                return false;
            var payload = message.ToByteArray();
            return client.WritePacket((int)PROTOCOL.IdPktRoomPassThroughReq, payload, payload.Length, allowCompression);
        }


    }
}

