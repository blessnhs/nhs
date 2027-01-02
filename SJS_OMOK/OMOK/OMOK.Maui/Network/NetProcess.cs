using System.Net;
using System.Net.Sockets;
using Microsoft.Maui.Controls;

namespace OMOK.Network;

public static class NetProcess
{
    public static volatile bool IsActivate = false;
    public static Client client = new();

    public const string ServerHost = "blessnhs.iptime.org";
    public const int ServerPort = 20000;
    public static volatile string? ServerIp;

    private static uint frontAttempt = (uint)Random.Shared.Next();
    private static long nextConnectAttempt;
    private static long loginDeadline;
    private static int reconnectFailures;
    private static DateTime heartbeatTime = DateTime.MinValue;

    public static event Action<string>? NoticeReceived;
    public static event Action<CHECK_NICKNAME_RES>? NickNameChecked;
    public static event Action<RANK_RES>? RankReceived;
    public static event Action<ROOM_LIST_RES>? RoomListReceived;
    public static event Action<CREATE_ROOM_RES>? CreateRoomReceived;
    public static event Action<ENTER_ROOM_RES>? EnterRoomReceived;
    public static event Action<NEW_USER_IN_ROOM_NTY>? NewUserInRoomReceived;
    public static event Action<LEAVE_ROOM_RES>? LeaveRoomReceived;
    public static event Action<OMOK_MOVE_RES>? OmokMoveReceived;
    public static event Action<BADUK_MOVE_RES>? BadukMoveReceived;
    public static event Action<BADUK_FINISH_NTY>? BadukFinishReceived;
    public static event Action<MY_GRADE_RES>? MyGradeReceived;
    public static event Action<GAME_RESULT_NTY>? GameResultReceived;
    public static event Action<ROOM_PASS_THROUGH_RES>? RoomMessageReceived;
    public static event Action<CHANNEL_USER_LIST_RES>? ChannelUserListReceived;
    public static event Action<CHANNEL_USER_SEARCH_RES>? ChannelUserSearchReceived;
    public static event Action? LoginCompleted;

    internal static void NotifyNoticeReceived(string notice) => NoticeReceived?.Invoke(notice);
    internal static void NotifyNickNameChecked(CHECK_NICKNAME_RES res) => NickNameChecked?.Invoke(res);
    internal static void NotifyRankReceived(RANK_RES res) => RankReceived?.Invoke(res);
    internal static void NotifyRoomListReceived(ROOM_LIST_RES res) => RoomListReceived?.Invoke(res);
    internal static void NotifyCreateRoom(CREATE_ROOM_RES res) => CreateRoomReceived?.Invoke(res);
    internal static void NotifyEnterRoom(ENTER_ROOM_RES res) => EnterRoomReceived?.Invoke(res);
    internal static void NotifyNewUserInRoom(NEW_USER_IN_ROOM_NTY res) => NewUserInRoomReceived?.Invoke(res);
    internal static void NotifyLeaveRoom(LEAVE_ROOM_RES res) => LeaveRoomReceived?.Invoke(res);
    internal static void NotifyOmokMove(OMOK_MOVE_RES res) => OmokMoveReceived?.Invoke(res);
    internal static void NotifyRoomMessage(ROOM_PASS_THROUGH_RES res) => RoomMessageReceived?.Invoke(res);
    internal static void NotifyBadukMove(BADUK_MOVE_RES res) => BadukMoveReceived?.Invoke(res);
    internal static void NotifyBadukFinish(BADUK_FINISH_NTY nty) => BadukFinishReceived?.Invoke(nty);
    internal static void NotifyMyGrade(MY_GRADE_RES res) => MyGradeReceived?.Invoke(res);
    internal static void NotifyGameResult(GAME_RESULT_NTY res) => GameResultReceived?.Invoke(res);
    internal static void NotifyChannelUserList(CHANNEL_USER_LIST_RES res) => ChannelUserListReceived?.Invoke(res);
    internal static void NotifyChannelUserSearch(CHANNEL_USER_SEARCH_RES res) => ChannelUserSearchReceived?.Invoke(res);

    public static void ResetReconnectBackoff()
    {
        reconnectFailures = 0;
        nextConnectAttempt = 0;
    }

    public static void start()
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
                var addresses = Dns.GetHostAddresses(ServerHost, AddressFamily.InterNetwork);
                if (addresses.Length == 0)
                    return;

                Array.Sort(addresses, (left, right) => string.CompareOrdinal(left.ToString(), right.ToString()));
                var ip = addresses[(int)(frontAttempt++ % (uint)addresses.Length)].ToString();
                if (!client.StartClient3(ip, ServerPort))
                    return;

                loginDeadline = Environment.TickCount64 + 30000;
            }
            catch (SocketException ex)
            {
                System.Diagnostics.Trace.TraceWarning("Front DNS lookup failed: {0}", ex.SocketErrorCode);
                return;
            }
        }

        if (!User.LoginSuccess)
            return;

        if (heartbeatTime < DateTime.Now)
        {
            SendMailList();
            SendReqRoomList();
            heartbeatTime = DateTime.Now.AddSeconds(30);
        }
    }

    public static void Loop()
    {
        var connection = client.socket;
        if (connection == null || !connection.Connected)
            return;

        while (ReferenceEquals(connection, client.socket) && client.PacketQueue.TryDequeue(out var data))
        {
            if (data == null)
                return;

            try
            {
                if (Packet.Dispatch(data))
                    continue;

                switch (data.Protocol)
                {
                    case (int)PROTOCOL.IdPktVersionRes:
                    {
                        var res = VERSION_RES.Parser.ParseFrom(data.Data);
                        User.Version = res.VarVersion;

                        if (User.isSwitching)
                            return;

                        if (!string.IsNullOrEmpty(User.Uid) && !string.IsNullOrEmpty(User.Token) && User.DBId < 0)
                        {
                            if (OMOK.Droid.MainActivity.activity?.IsGoogleTokenExpired() == true)
                            {
                                client.ClearSocket();
                                OMOK.Droid.MainActivity.activity.RefreshExpiredGoogleToken();
                            }
                            else
                            {
                                SendLogin(User.Uid, User.Token);
                            }
                        }
                        else if (User.DBId < 0)
                        {
                            client.ClearSocket();
                        }
                        else if (User.DBId >= 0)
                        {
                            var ext = DependencyService.Get<IMethodExt>();
                            SendReconnect(ext?.MachineId() ?? "", ext?.MachineName() ?? "OMOK", User.Token, User.DBId, User.EMail, User.myInfo.NickName);
                        }
                        break;
                    }

                    case (int)PROTOCOL.IdPktReconnectRes:
                    {
                        var res = RECONNECT_RES.Parser.ParseFrom(data.Data);
                        if (res.VarCode == ErrorCode.Success)
                        {
                            reconnectFailures = 0;
                            nextConnectAttempt = 0;
                            User.LoginSuccess = true;
                            User.IsLogin = true;
                            User.state = PlayerState.Lobby;

                            SendNoticeReq();
                            SendReqRoomList();

                            MainThread.BeginInvokeOnMainThread(() =>
                            {
                                User.NotifySessionUpdated();
                                LoginCompleted?.Invoke();
                            });
                        }
                        else if (res.VarCode == ErrorCode.DataBaseError)
                        {
                            client.ClearSocket();
                        }
                        else
                        {
                            bool guest = User.IsGuest;
                            IsActivate = false;
                            User.ClearSavedSession();
                            client.ClearSocket();
                            if (guest)
                                OMOK.Droid.MainActivity.activity?.RestartGuestAfterSessionInvalid();
                            else
                                OMOK.Droid.MainActivity.activity?.StartInteractiveSignInAfterSessionInvalid();
                        }
                        break;
                    }

                    case (int)PROTOCOL.IdPktLoginRes:
                    {
                        var res = LOGIN_RES.Parser.ParseFrom(data.Data);
                        if (res.VarCode == ErrorCode.Success)
                        {
                            reconnectFailures = 0;
                            nextConnectAttempt = 0;
                            User.LoginSuccess = true;
                            User.IsLogin = true;
                            User.state = PlayerState.Lobby;

                            User.DBId = res.VarIndex;
                            User.Id = res.HasVarPlayerId ? res.VarPlayerId : res.VarIndex;
                            if (!string.IsNullOrEmpty(res.VarEmail))
                                User.EMail = res.VarEmail;
                            if (!string.IsNullOrEmpty(res.VarName))
                                User.myInfo.NickName = res.VarName;
                            if (!string.IsNullOrEmpty(res.VarToken))
                                User.Token = res.VarToken;
                            if (!string.IsNullOrEmpty(res.VarLocale))
                                User.Locale = res.VarLocale;

                            User.myInfo.win = res.VarWin;
                            User.myInfo.lose = res.VarLose;
                            User.myInfo.draw = res.VarDraw;
                            User.myInfo.score = res.VarScore;
                            User.myInfo.rank = res.VarRank;
                            User.myInfo.level = res.VarLevel;

                            User.SaveSession();

                            SendNoticeReq();
                            SendReqRoomList();

                            MainThread.BeginInvokeOnMainThread(() =>
                            {
                                DependencyService.Get<IMethodExt>()?.ShowToast(User.IsGuest ? "게스트로 로그인했습니다." : "구글 로그인 완료!");
                                User.NotifySessionUpdated();
                                LoginCompleted?.Invoke();
                            });
                        }
                        else if (res.VarCode == ErrorCode.LoginFailed)
                        {
                            bool guest = User.IsGuest;
                            IsActivate = false;
                            User.ClearSavedSession();
                            client.ClearSocket();
                            if (guest)
                                DependencyService.Get<IMethodExt>()?.ShowToast("서버가 게스트 로그인을 받아 주지 않았습니다. Google로 로그인해 주세요.");
                            else
                                OMOK.Droid.MainActivity.activity?.StartInteractiveSignInAfterSessionInvalid();
                        }
                        else
                        {
                            client.ClearSocket();
                        }
                        break;
                    }

                    case (int)PROTOCOL.IdPktClientKick:
                    {
                        IsActivate = false;
                        User.ClearSavedSession();
                        client.ClearSocket();
                        MainThread.BeginInvokeOnMainThread(() =>
                        {
                            DependencyService.Get<IMethodExt>()?.ShowToast("다른 기기에서 로그인하여 연결이 종료되었습니다.");
                        });
                        break;
                    }
                }
            }
            catch (Exception ex)
            {
                System.Diagnostics.Trace.TraceWarning("OMOK NetProcess.Loop error: {0}", ex.Message);
            }
        }
    }

    public static bool SendVersion()
    {
        if (client == null || client.socket == null || !client.socket.Connected)
            return false;
        return Packet.Send(new VERSION_REQ());
    }

    // HUB 채널(게임) 지정. LOGIN_REQ / RECONNECT_REQ 바로 앞에 보내며 응답은 기다리지 않는다.
    private static bool SendChannelEnter() =>
        Packet.Send(new CHANNEL_ENTER_REQ { VarChannelId = (int)CHANNEL_ID.ChannelOmok });

    public static bool SendLogin(string uid, string token)
    {
        if (!SendChannelEnter())
            return false;

        var ext = DependencyService.Get<IMethodExt>();
        return Packet.Send(new LOGIN_REQ
        {
            VarUid = uid ?? "",
            VarToken = token ?? "",
            VarCamName = ext?.MachineName() ?? "OMOK",
            VarMachineId = ext?.MachineId() ?? "",
            VarIp = client?.LocalIp() ?? ""
        });
    }

    public static bool SendReconnect(string machineId, string machineName, string token, long index, string email, string name)
    {
        if (!SendChannelEnter())
            return false;

        return Packet.Send(new RECONNECT_REQ
        {
            VarMachineId = machineId ?? "",
            VarMachineName = machineName ?? "OMOK",
            VarToken = token ?? "",
            VarIndex = index,
            VarEmail = email ?? "",
            VarName = name ?? "",
            VarIp = client?.LocalIp() ?? ""
        });
    }

    public static void SendMailList() => Packet.Send(new MAIL_LIST_REQ());
    public static void SendNoticeReq() => Packet.Send(new NOTICE_REQ());
    public static void SendReqRoomList() => Packet.Send(new ROOM_LIST_REQ());

    // 오목 채널의 접속 유저 목록 / 이름 검색 (한 번에 최대 50명)
    public static void SendChannelUserList(int offset = 0) =>
        Packet.Send(new CHANNEL_USER_LIST_REQ { VarOffset = offset });
    public static void SendChannelUserSearch(string keyword) =>
        Packet.Send(new CHANNEL_USER_SEARCH_REQ { VarKeyword = keyword ?? "" });

    public static void RequestBadukSpectatorBoard(int roomId) =>
        Packet.Send(new ROOM_LIST_REQ { WatchBadukRoom = roomId });
    public static void SendMatch(GameType gameType = GameType.GameOmok) =>
        Packet.Send(new MATCH_REQ { VarGameType = gameType });

    public static void SendCancelMatchMessage(GameType gameType = GameType.GameOmok) =>
        Packet.Send(new CANCEL_MATCH_REQ { VarGameType = gameType });

    public static void SendRank() => Packet.Send(new RANK_REQ());
    public static void SendMyGrade() => Packet.Send(new MY_GRADE_REQ());

    public static void SendBadukMove(int x, int y, bool isPass = false, int roomNumber = 0)
    {
        Packet.Send(new BADUK_MOVE_REQ
        {
            VarRoomNumber = roomNumber > 0 ? roomNumber : User.CurrentRoomId,
            VarX = x,
            VarY = y,
            VarPass = isPass
        });
    }

    public static void SendCheckNickName(string name)
    {
        Packet.Send(new CHECK_NICKNAME_REQ { VarName = name ?? "" });
    }

    public static void SendLeaveRoom(int roomNumber)
    {
        Packet.Send(new LEAVE_ROOM_REQ
        {
            VarId = (int)User.Id,
            VarRoomNumber = roomNumber > 0 ? roomNumber : User.CurrentRoomId
        });
    }

    public static void SendQNS(string msg)
    {
        Packet.Send(new QNA_REQ { VarMessage = msg ?? "" });
    }

    public static void SendOmokMove(int x, int y, eTeam team, int roomNumber = 0)
    {
        int flag = 0;
        byte color = (byte)(team == eTeam.White ? 0 : 1);
        Helper.SET_X_Y_COLOR((sbyte)x, (sbyte)y, color, ref flag);

        Packet.Send(new OMOK_MOVE_REQ
        {
            VarRoomNumber = roomNumber > 0 ? roomNumber : User.CurrentRoomId,
            VarX = x,
            VarY = y,
            VarColor = color,
            VarMessageInt = flag
        });
    }

    public static void SendRoomMessage(int roomNumber, string message, int messageInt = 0)
    {
        Packet.Send(new ROOM_PASS_THROUGH_REQ
        {
            VarRoomNumber = roomNumber > 0 ? roomNumber : User.CurrentRoomId,
            VarMessage = message ?? "",
            VarMessageInt = messageInt
        });
    }
}
