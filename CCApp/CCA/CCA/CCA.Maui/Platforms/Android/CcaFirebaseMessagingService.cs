using System;
using Android.App;
using Android.Content;
using Android.Gms.Tasks;
using DependencyHelper.Droid;
using Firebase.Messaging;

namespace CCA.Droid
{
    // =====================================================================
    // 앱이 완전히 종료(Kill)된 상태에서도 움직임·소리·배터리 경고 FCM 푸시를 수신한다.
    // =====================================================================
    [Service(Exported = false)]
    [IntentFilter(new[] { "com.google.firebase.MESSAGING_EVENT" })]
    public sealed class CcaFirebaseMessagingService : FirebaseMessagingService
    {
        public override void OnNewToken(string token)
        {
            base.OnNewToken(token);
            if (string.IsNullOrWhiteSpace(token))
                return;

            try
            {
                User.SetFcmToken(token);
                if (User.LoginSuccess)
                    NetProcess.SendRegisterPushToken(token);
            }
            catch (Exception ex)
            {
                ErrorReporter.Report("FCM", ex, "OnNewToken");
            }
        }

        public override void OnMessageReceived(RemoteMessage message)
        {
            base.OnMessageReceived(message);
            if (message == null)
                return;

            try
            {
                var data = message.Data;
                var notif = message.GetNotification();

                string machineId = data != null && data.TryGetValue("machineId", out var mid) ? mid : "";
                string camName = data != null && data.TryGetValue("camName", out var cn) ? cn : "카메라";
                int alertTypeInt = data != null && data.TryGetValue("alertType", out var at) && int.TryParse(at, out var parsedType) ? parsedType : 0;
                int level = data != null && data.TryGetValue("level", out var lv) && int.TryParse(lv, out var parsedLv) ? parsedLv : 0;

                var alertType = (AlertEventType)alertTypeInt;
                string title = !string.IsNullOrWhiteSpace(notif?.Title)
                    ? notif.Title
                    : (alertType == AlertEventType.AlertSound ? "CCA 소리 감지"
                        : alertType == AlertEventType.AlertBatteryLow ? "CCA 배터리 부족 경고"
                        : "CCA 움직임 감지");

                string body = !string.IsNullOrWhiteSpace(notif?.Body)
                    ? notif.Body
                    : (alertType == AlertEventType.AlertSound ? $"{camName}에서 큰 소리가 감지되었습니다. ({level}%)"
                        : alertType == AlertEventType.AlertBatteryLow ? $"{camName}의 배터리가 부족합니다. ({level}%)"
                        : $"{camName}에서 움직임이 감지되었습니다. ({level}%)");

                EventHistoryStore.Add(camName, machineId, alertType, level);
                Method_Android.ShowAlertNotificationStatic(title, body);
            }
            catch (Exception ex)
            {
                ErrorReporter.Report("FCM", ex, "OnMessageReceived");
            }
        }

        /// 앱 시작 시 현재 기기의 FCM 토큰을 비동기 조회해 캐시 + HUB 서버에 등록한다.
        public static void FetchAndRegisterToken()
        {
            try
            {
                FirebaseMessaging.Instance.GetToken().AddOnCompleteListener(new TokenCompleteListener());
            }
            catch (Exception ex)
            {
                Android.Util.Log.Warn("CCA.FCM", $"FCM GetToken skipped: {ex.Message}");
            }
        }

        private sealed class TokenCompleteListener : Java.Lang.Object, IOnCompleteListener
        {
            public void OnComplete(Android.Gms.Tasks.Task task)
            {
                try
                {
                    if (task == null || !task.IsSuccessful)
                        return;
                    string token = task.Result?.ToString();
                    if (string.IsNullOrWhiteSpace(token))
                        return;

                    User.SetFcmToken(token);
                    if (User.LoginSuccess)
                        NetProcess.SendRegisterPushToken(token);
                }
                catch
                {
                }
            }
        }
    }
}
