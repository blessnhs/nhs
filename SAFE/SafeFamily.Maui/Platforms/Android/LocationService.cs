using Android.App;
using Android.Content;
using Android.Content.PM;
using Android.Gms.Extensions;
using Android.Gms.Location;
using Android.OS;
using AndroidX.Core.App;
using AndroidX.Core.Content;
using AndroidX.Core.Location;
using Location = Android.Locations.Location;
using LocationManager = Android.Locations.LocationManager;

namespace SafeFamily;

/// <summary>
/// 자녀 폰에서 위치를 재서 보내는 포그라운드 서비스. 도는 동안 "위치를 공유하고 있습니다" 알림이 항상 보인다.
/// </summary>
[Service(Exported = false, ForegroundServiceType = ForegroundService.TypeLocation)]
public sealed class LocationService : Service
{
    private const string ChannelId = "location";
    private const int NotificationId = 1;
    private const long IntervalMs = 2 * 60 * 1000;
    private const int SendTimeoutMs = 40 * 1000;

    private IFusedLocationProviderClient? _client;
    private Callback? _callback;
    private SettingReceiver? _settingReceiver;

    public static bool IsRunning { get; private set; }

    /// <summary>시작한다. 권한이 없거나 안드로이드가 막으면 false</summary>
    /// <param name="appVisible">
    /// 앱 화면이 보이는지. 보일 때는 StartService 를 쓴다. StartForegroundService 는 10초 안에 알림을 띄우지 못하면
    /// 안드로이드가 앱을 종료하는데, 느린 폰에서 앱을 여는 중이면 그 시간을 넘길 수 있다.
    /// </param>
    public static bool TryStart(Context context, bool appVisible)
    {
        if (!HasPermission(context))
            return false;
        try
        {
            var intent = new Intent(context, typeof(LocationService));
            if (appVisible)
                context.StartService(intent);
            else
                ContextCompat.StartForegroundService(context, intent);
            return true;
        }
        catch (Java.Lang.IllegalStateException ex)
        {
            // 앱이 화면에 없을 때 시작하는 것을 막는 안드로이드의 제한
            Android.Util.Log.Warn("SafeFamily", $"Location service not started: {ex.GetType().Name}");
            return false;
        }
    }

    /// <summary>지금 위치를 한 번 잰다. 권한이 없거나 위치를 찾지 못하면 null</summary>
    public static async Task<Location?> LocateNowAsync(Context context)
    {
        if (!HasPermission(context))
            return null;
        try
        {
            return await LocationServices.GetFusedLocationProviderClient(context)
                .GetCurrentLocation(Priority.PriorityHighAccuracy, null).AsAsync<Location>();
        }
        catch (Java.Lang.Exception ex)
        {
            Android.Util.Log.Warn("SafeFamily", $"Current location not available: {ex.GetType().Name}");
            return null;
        }
    }

    public static void Stop(Context context) => context.StopService(new Intent(context, typeof(LocationService)));

    public static bool HasPermission(Context context) => Has(context, Android.Manifest.Permission.AccessFineLocation);

    /// <summary>앱을 열지 않아도(폰을 다시 켠 뒤 등) 위치를 쓸 수 있는지</summary>
    public static bool HasBackgroundPermission(Context context) =>
        !OperatingSystem.IsAndroidVersionAtLeast(29) || Has(context, Android.Manifest.Permission.AccessBackgroundLocation);

    public static bool IsLocationTurnedOn(Context context) =>
        context.GetSystemService(Context.LocationService) is LocationManager manager && LocationManagerCompat.IsLocationEnabled(manager);

    private static bool Has(Context context, string permission) =>
        ContextCompat.CheckSelfPermission(context, permission) == Permission.Granted;

    public override IBinder? OnBind(Intent? intent) => null;

    public override StartCommandResult OnStartCommand(Intent? intent, StartCommandFlags flags, int startId)
    {
        try
        {
            var notification = BuildNotification();
            if (OperatingSystem.IsAndroidVersionAtLeast(29))
                StartForeground(NotificationId, notification, ForegroundService.TypeLocation);
            else
                StartForeground(NotificationId, notification);
        }
        catch (Exception ex) when (ex is Java.Lang.SecurityException or Java.Lang.IllegalStateException)
        {
            // 도는 중에 권한을 끄면 안드로이드가 앱을 껐다가 이 서비스를 다시 부르는데, 그때 여기로 온다.
            Android.Util.Log.Warn("SafeFamily", $"Location service stopped: {ex.GetType().Name}");
            App.Current.OnSharingInterrupted();
            StopSelf();
            return StartCommandResult.NotSticky;
        }

        if (!App.Current.SharingEnabled)
        {
            StopSelf();
            return StartCommandResult.NotSticky;
        }
        if (_client == null)
        {
            Begin();
            App.Current.ShowState();
        }
        return StartCommandResult.Sticky;
    }

    public override void OnDestroy()
    {
        IsRunning = false;
        if (_client != null && _callback != null)
            _client.RemoveLocationUpdates(_callback);
        if (_settingReceiver != null)
            UnregisterReceiver(_settingReceiver);
        _client = null;
        base.OnDestroy();
    }

    private void Begin()
    {
        _callback = new Callback(this);
        _client = LocationServices.GetFusedLocationProviderClient(this);
        var request = new LocationRequest.Builder(Priority.PriorityHighAccuracy, IntervalMs)
            .SetMinUpdateIntervalMillis(IntervalMs / 2)
            .Build();
        _client.RequestLocationUpdates(request, _callback, Looper.MainLooper);

        _settingReceiver = new SettingReceiver();
        ContextCompat.RegisterReceiver(this, _settingReceiver, new IntentFilter(LocationManager.ModeChangedAction), ContextCompat.ReceiverNotExported);
        IsRunning = true;
        if (!IsLocationTurnedOn(this))
            _ = App.Current.Reporter.ReportOffAsync();
    }

    // 화면이 꺼져 있으면 CPU 가 바로 잠들 수 있어, 다 보낼 때까지만 깨워 둔다.
    private async void Send(Location location)
    {
        var power = (PowerManager)GetSystemService(PowerService)!;
        var wakeLock = power.NewWakeLock(WakeLockFlags.Partial, "SafeFamily:location")!;
        wakeLock.Acquire(SendTimeoutMs + 5000);
        try
        {
            await App.Current.Reporter.ReportAsync(location.Latitude, location.Longitude,
                location.HasAccuracy ? location.Accuracy : 0, location.ElapsedRealtimeNanos / 1_000_000)
                .WaitAsync(TimeSpan.FromMilliseconds(SendTimeoutMs));
        }
        catch (TimeoutException)
        {
            // 연결이 안 되는 곳. LocationReporter 가 들고 있다가 나중에 보낸다.
        }
        finally
        {
            if (wakeLock.IsHeld)
                wakeLock.Release();
        }
    }

    private Notification BuildNotification()
    {
        var manager = NotificationManagerCompat.From(this)!;
        manager.CreateNotificationChannel(new NotificationChannelCompat.Builder(ChannelId, NotificationManagerCompat.ImportanceLow)
            .SetName("위치 공유")!.Build()!);

        var open = PendingIntent.GetActivity(this, 0, new Intent(this, typeof(MainActivity)), PendingIntentFlags.Immutable);
        return new NotificationCompat.Builder(this, ChannelId)
            .SetSmallIcon(Resource.Drawable.ic_location)!
            .SetContentTitle("보호자에게 위치를 공유하고 있습니다")!
            .SetContentText("멈추려면 눌러서 앱을 여세요.")!
            .SetContentIntent(open)!
            .SetOngoing(true)!
            .SetCategory(NotificationCompat.CategoryService)!
            .Build()!;
    }

    private sealed class Callback(LocationService service) : LocationCallback
    {
        public override void OnLocationResult(LocationResult result)
        {
            if (result.LastLocation is { } location)
                service.Send(location);
        }
    }

    /// <summary>폰의 위치 기능(GPS)을 끄면 보호자에게 꺼짐으로 보이게 한다. 다시 켜면 다음 위치가 저절로 나간다.</summary>
    private sealed class SettingReceiver : BroadcastReceiver
    {
        public override void OnReceive(Context? context, Intent? intent)
        {
            if (context != null && !IsLocationTurnedOn(context))
                _ = App.Current.Reporter.ReportOffAsync();
        }
    }
}

/// <summary>폰을 다시 켜거나 앱을 업데이트한 뒤, 자녀가 켜 둔 위치 공유를 이어 간다.</summary>
[BroadcastReceiver(Exported = false)]
[IntentFilter([Intent.ActionBootCompleted, Intent.ActionMyPackageReplaced])]
public sealed class RestartReceiver : BroadcastReceiver
{
    public override void OnReceive(Context? context, Intent? intent)
    {
        if (context != null && App.Current.SharingEnabled && LocationService.HasBackgroundPermission(context))
            LocationService.TryStart(context, appVisible: false);
    }
}
