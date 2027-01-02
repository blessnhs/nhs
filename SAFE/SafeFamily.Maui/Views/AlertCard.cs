namespace SafeFamily.Views;

/// <summary>보호자가 SOS 를 못 받을 수 있는 상태면 알려 준다. 문제가 없으면 보이지 않는다.</summary>
public sealed class AlertCard : ContentView
{
    private (bool Enabled, bool NoPush)? _shown;

    public void Show()
    {
        var state = (Enabled: Alerts.Enabled, NoPush: Alerts.PushAvailable == false);
        if (_shown == state)
            return;
        _shown = state;
        IsVisible = !state.Enabled || state.NoPush;

        var rows = new VerticalStackLayout { Spacing = 10 };
        rows.Add(new Label
        {
            Text = state.Enabled ? "앱을 닫으면 알림을 받을 수 없습니다" : "알림이 꺼져 있습니다",
            FontSize = 18,
            FontAttributes = FontAttributes.Bold,
            TextColor = Ui.Danger,
        });
        rows.Add(Ui.Body(state.Enabled
            ? "이 폰에서 푸시 알림을 쓸 수 없습니다. 앱을 열어 두었을 때만 SOS와 안심 구역 알림이 옵니다."
            : "켜야 자녀의 SOS와 안심 구역 알림을 받을 수 있습니다."));
        if (!state.Enabled)
            rows.Add(Ui.PrimaryButton("알림 켜기", TurnOnAsync));
        Content = Ui.Card(rows);
    }

    private static async Task TurnOnAsync()
    {
        if (OperatingSystem.IsAndroidVersionAtLeast(33))
            await Permissions.RequestAsync<Permissions.PostNotifications>();
        if (!Alerts.Enabled &&
            await Ui.ConfirmAsync("알림 켜기", "설정의 알림에서 이 앱의 알림과 'SOS'를 켜 주세요.", "설정 열기"))
            AppInfo.Current.ShowSettingsUI();
        App.Current.ShowState();
    }
}
