using Android.Content;

namespace SafeFamily.Views;

/// <summary>자녀 폰에만 보이는 위치 공유 상태와 켜기/멈추기 버튼</summary>
public sealed class SharingCard : ContentView
{
    private static Context Context => Android.App.Application.Context;

    [System.Runtime.Versioning.SupportedOSPlatform("android29.0")]
    private sealed class BackgroundLocation : Permissions.BasePlatformPermission
    {
        public override (string androidPermission, bool isRuntime)[] RequiredPermissions =>
            [(Android.Manifest.Permission.AccessBackgroundLocation, true)];
    }

    public void Show(SAFE_LOCATION? mine)
    {
        var app = App.Current;
        var rows = new VerticalStackLayout { Spacing = 10 };
        if (!app.SharingEnabled)
        {
            rows.Add(State("위치 공유가 꺼져 있습니다", Ui.SubText));
            rows.Add(Ui.Body("켜면 이 폰의 위치가 보호자에게 보입니다."));
            rows.Add(Ui.PrimaryButton("위치 공유 켜기", StartAsync));
        }
        else if (!LocationService.IsRunning || !LocationService.IsLocationTurnedOn(Context))
        {
            bool permission = LocationService.HasPermission(Context);
            rows.Add(State("위치를 보낼 수 없습니다", Ui.Danger));
            rows.Add(Ui.Body(!permission ? "이 앱의 위치 권한이 꺼져 있습니다." :
                !LocationService.IsLocationTurnedOn(Context) ? "폰의 위치(GPS) 기능이 꺼져 있습니다. 켜면 다시 공유됩니다." :
                "위치 공유가 멈췄습니다. 다시 켜 주세요."));
            if (!permission || !LocationService.IsRunning)
                rows.Add(Ui.PrimaryButton("다시 켜기", StartAsync));
            rows.Add(Ui.SubButton("위치 공유 멈추기", StopAsync));
        }
        else
        {
            rows.Add(State("보호자에게 위치를 공유하고 있습니다", Ui.Online));
            rows.Add(Ui.Body(mine is { HasVarMeasuredAt: true } ? $"마지막으로 보낸 위치: {Ui.Ago(mine.VarMeasuredAt)}" : "첫 위치를 찾고 있습니다."));
            if (!LocationService.HasBackgroundPermission(Context))
            {
                rows.Add(Ui.Body("지금은 폰을 껐다 켜면 앱을 다시 열어야 공유됩니다."));
                rows.Add(Ui.SubButton("'항상 허용'으로 바꾸기", AskBackgroundAsync));
            }
            rows.Add(Ui.SubButton("위치 공유 멈추기", StopAsync));
        }
        Content = Ui.Card(rows);
    }

    private static Label State(string text, Color color) => new() { Text = text, FontSize = 18, FontAttributes = FontAttributes.Bold, TextColor = color };

    private static async Task StartAsync()
    {
        // 권한을 묻기 전에 무엇을 왜 보내는지 먼저 알린다. (Play 정책의 사전 고지)
        if (!await Ui.ConfirmAsync("위치 공유", "자녀 안심은 이 폰의 위치를 약 2분마다 수집해 우리 가족의 보호자에게 보여 줍니다. 앱을 닫거나 사용하지 않을 때도 수집합니다. 보호자가 정한 안심 구역에 들어가거나 나가면 보호자에게 알림이 갑니다.\n\n공유하는 동안 알림이 계속 보이고, 언제든 멈출 수 있습니다.", "동의하고 켜기"))
            return;

        if (await Permissions.RequestAsync<Permissions.LocationWhenInUse>() != PermissionStatus.Granted || !LocationService.HasPermission(Context))
        {
            if (await Ui.ConfirmAsync("위치 권한", "설정에서 이 앱의 위치 권한을 허용하고 '정확한 위치 사용'을 켜 주세요.", "설정 열기"))
                AppInfo.Current.ShowSettingsUI();
            return;
        }
        if (OperatingSystem.IsAndroidVersionAtLeast(33))
            await Permissions.RequestAsync<Permissions.PostNotifications>();    // 거절해도 공유는 된다

        if (!App.Current.StartSharing())
            await Ui.AlertAsync("위치 공유를 시작하지 못했습니다. 다시 시도해 주세요.");
        else if (!LocationService.IsLocationTurnedOn(Context))
            await Ui.AlertAsync("폰의 위치(GPS) 기능이 꺼져 있습니다. 켜야 위치가 공유됩니다.");
        else if (!LocationService.HasBackgroundPermission(Context))
            await AskBackgroundAsync();
    }

    private static async Task AskBackgroundAsync()
    {
        if (!await Ui.ConfirmAsync("'항상 허용' 권한", "폰을 껐다 켠 뒤에도 위치를 계속 공유하려면 다음 화면에서 '항상 허용'을 골라 주세요.", "계속"))
            return;
        if (OperatingSystem.IsAndroidVersionAtLeast(29))
            await Permissions.RequestAsync<BackgroundLocation>();
        if (!LocationService.HasBackgroundPermission(Context) &&
            await Ui.ConfirmAsync("'항상 허용' 권한", "아직 '항상 허용'이 아닙니다. 설정의 권한 > 위치에서 바꿀 수 있습니다.", "설정 열기"))
            AppInfo.Current.ShowSettingsUI();
    }

    private static async Task StopAsync()
    {
        if (!await Ui.ConfirmAsync("위치 공유 멈추기", "보호자에게는 마지막 위치와 '위치 공유 꺼짐'이 보입니다. 멈출까요?", "멈추기"))
            return;
        if (!await App.Current.StopSharingAsync())
            await Ui.AlertAsync("위치 공유를 멈췄습니다. 지금은 연결이 없어서, 다시 연결되면 보호자에게 표시됩니다.");
    }
}
