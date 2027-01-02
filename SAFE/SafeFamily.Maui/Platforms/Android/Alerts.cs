using Android.App;
using Android.Content;
using Android.Gms.Extensions;
using Android.Media;
using AndroidX.Core.App;
using Firebase.Messaging;

namespace SafeFamily;

/// <summary>
/// 안심 구역, SOS 등의 알림. 앱이 접속 중이면 HUB 가 바로 보내고, 꺼져 있으면 FCM 푸시로 와서 안드로이드가 직접 띄운다.
/// </summary>
public static class Alerts
{
    // 채널 이름은 HUB 의 HubPackets_Safe.cpp 와 같아야 한다.
    private const string SosChannel = "sos";
    private const string InfoChannel = "alerts";
    // FCM 이 직접 띄우는 알림은 번호가 0 이다. 같은 번호와 태그를 써야 같은 알림이 둘로 나뉘지 않는다.
    private const int NotificationId = 0;
    private static readonly TimeSpan SameAlertWindow = TimeSpan.FromSeconds(30);

    private static readonly object Lock = new();
    private static (string Tag, string Body, long At) _last;

    private static Context Context => Android.App.Application.Context;

    /// <summary>이 폰이 FCM 푸시를 받을 수 있는지. 아직 모르면 null</summary>
    public static bool? PushAvailable { get; private set; }

    /// <summary>사용자가 이 앱의 알림을 켜 두었는지</summary>
    public static bool Enabled
    {
        get
        {
            var manager = NotificationManagerCompat.From(Context)!;
            return manager.AreNotificationsEnabled() &&
                manager.GetNotificationChannelCompat(SosChannel)?.Importance != NotificationManagerCompat.ImportanceNone;
        }
    }

    /// <summary>푸시가 오기 전에 채널이 있어야 하므로 앱이 시작될 때 부른다.</summary>
    public static void CreateChannels()
    {
        var manager = NotificationManagerCompat.From(Context)!;
        // SOS 는 폰이 무음이어도 들리도록 알람 소리로 울린다.
        manager.CreateNotificationChannel(new NotificationChannelCompat.Builder(SosChannel, NotificationManagerCompat.ImportanceHigh)
            .SetName("SOS")!
            .SetSound(RingtoneManager.GetDefaultUri(RingtoneType.Alarm),
                new AudioAttributes.Builder().SetUsage(AudioUsageKind.Alarm)!.Build())!
            .SetVibrationPattern([0, 800, 400, 800, 400, 800])!
            .Build()!);
        manager.CreateNotificationChannel(new NotificationChannelCompat.Builder(InfoChannel, NotificationManagerCompat.ImportanceHigh)
            .SetName("안심 구역과 위치 알림")!
            .Build()!);
    }

    public static void Show(bool sos, string title, string body, string tag)
    {
        lock (Lock)
        {
            // 앱이 열려 있으면 같은 알림이 HUB 와 FCM 두 곳에서 온다.
            long now = Android.OS.SystemClock.ElapsedRealtime();
            if (_last.Tag == tag && _last.Body == body && now - _last.At < SameAlertWindow.TotalMilliseconds)
                return;
            _last = (tag, body, now);
        }

        var open = PendingIntent.GetActivity(Context, 0, new Intent(Context, typeof(MainActivity)), PendingIntentFlags.Immutable);
        var notification = new NotificationCompat.Builder(Context, sos ? SosChannel : InfoChannel)
            .SetSmallIcon(Resource.Drawable.ic_location)!
            .SetContentTitle(title)!
            .SetContentText(body)!
            .SetStyle(new NotificationCompat.BigTextStyle().BigText(body))!
            .SetPriority(NotificationCompat.PriorityHigh)!
            .SetContentIntent(open)!
            .SetAutoCancel(true)!
            .Build()!;
        NotificationManagerCompat.From(Context)!.Notify(tag, NotificationId, notification);
    }

    /// <returns>이 폰의 푸시 토큰. 푸시를 쓸 수 없으면 null</returns>
    public static async Task<string?> GetPushTokenAsync()
    {
        try
        {
            var token = await FirebaseMessaging.Instance.GetToken().AsAsync<Java.Lang.String>();
            PushAvailable = true;
            return token.ToString();
        }
        catch (Exception ex) when (ex is Java.Lang.Throwable or InvalidOperationException)
        {
            // google-services.json 없이 빌드했거나, 구글 플레이 서비스가 없거나, 인터넷이 안 되는 경우
            Android.Util.Log.Warn("SafeFamily", $"No push token: {ex.GetType().Name}");
            PushAvailable = false;
            return null;
        }
    }

    /// <summary>로그아웃한 폰에 알림이 오지 않게 한다. 지운 토큰은 HUB 가 다음에 보낼 때 정리한다.</summary>
    public static void ForgetPushToken()
    {
        try
        {
            FirebaseMessaging.Instance.DeleteToken();
        }
        catch (Java.Lang.IllegalStateException)
        {
            // google-services.json 없이 빌드한 경우. 등록한 토큰도 없다.
        }
    }
}

/// <summary>앱 화면이 보일 때만 불린다. 보이지 않을 때 온 푸시는 안드로이드가 직접 알림으로 띄운다.</summary>
[Service(Exported = false)]
[IntentFilter(["com.google.firebase.MESSAGING_EVENT"])]
public sealed class PushService : FirebaseMessagingService
{
    public override void OnNewToken(string token) => App.Current.RegisterPush();

    public override void OnMessageReceived(RemoteMessage message)
    {
        if (message.GetNotification() is not { } notification)
            return;
        message.Data.TryGetValue("tag", out var tag);
        message.Data.TryGetValue("kind", out var kind);
        Alerts.Show(kind == ((int)SAFE_ALERT_KIND.SafeAlertSos).ToString(), notification.Title ?? "", notification.Body ?? "", tag ?? "");
    }
}
