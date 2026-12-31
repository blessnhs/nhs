using OMOK.Views;

namespace OMOK;

public static partial class Packet
{
    static void RegisterAll()
    {
        On<NOTICE_RES>(res =>
        {
            string notice = string.Join("   |   ", res.VarList.Select(n => n.VarContent).Where(s => !string.IsNullOrWhiteSpace(s)));
            if (!string.IsNullOrEmpty(notice))
                MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyNoticeReceived(notice));
        });

        On<CHECK_NICKNAME_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyNickNameChecked(res));
        });

        On<RANK_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyRankReceived(res));
        });

        On<ROOM_LIST_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyRoomListReceived(res));
        });

        On<CREATE_ROOM_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyCreateRoom(res));
        });

        On<ENTER_ROOM_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyEnterRoom(res));
        });

        On<NEW_USER_IN_ROOM_NTY>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyNewUserInRoom(res));
        });

        On<LEAVE_ROOM_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyLeaveRoom(res));
        });

        On<OMOK_MOVE_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyOmokMove(res));
        });

        On<GAME_RESULT_NTY>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyGameResult(res));
        });

        On<BADUK_MOVE_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyBadukMove(res));
        });

        On<BADUK_FINISH_NTY>(nty =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyBadukFinish(nty));
        });

        On<CHANNEL_USER_LIST_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyChannelUserList(res));
        });

        On<CHANNEL_USER_SEARCH_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyChannelUserSearch(res));
        });

        On<MY_GRADE_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyMyGrade(res));
        });

        On<ROOM_PASS_THROUGH_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() => Network.NetProcess.NotifyRoomMessage(res));
        });

        On<QNA_RES>(res =>
        {
            MainThread.BeginInvokeOnMainThread(() =>
            {
                string msg = res.VarCode == ErrorCode.Success
                    ? (User.Locale == "ko" ? "문의가 전송되었습니다." : "Inquiry sent.")
                    : (User.Locale == "ko" ? "전송에 실패했습니다." : "Failed to send.");
                Microsoft.Maui.Controls.DependencyService.Get<IMethodExt>()?.ShowToast(msg);
            });
        });
    }
}
