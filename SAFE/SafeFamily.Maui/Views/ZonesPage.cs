using SafeFamily.Network;

namespace SafeFamily.Views;

/// <summary>보호자가 안심 구역을 보고, 추가하고, 지우는 화면</summary>
public sealed class ZonesPage : ContentPage
{
    private readonly VerticalStackLayout _zones = new() { Spacing = 10 };

    public ZonesPage()
    {
        BackgroundColor = Ui.Background;
        Content = new ScrollView
        {
            Content = new VerticalStackLayout
            {
                Padding = 24,
                Spacing = 16,
                Children =
                {
                    Ui.Title("안심 구역"),
                    Ui.Body("자녀가 들어오거나 나가면 모든 보호자에게 알림이 갑니다. 위치를 약 2분마다 확인하므로 몇 분 늦을 수 있고, 자녀의 위치 공유가 꺼져 있거나 인터넷이 끊기면 알림이 오지 않습니다."),
                    _zones,
                    Ui.PrimaryButton("안심 구역 추가", () => Navigation.PushModalAsync(new ZoneEditPage())),
                    Ui.SubButton("닫기", () => Navigation.PopModalAsync()),
                },
            },
        };
        Appearing += (_, _) => { App.Current.Family.Changed += OnChanged; Render(); };
        Disappearing += (_, _) => App.Current.Family.Changed -= OnChanged;
    }

    private void OnChanged() => MainThread.BeginInvokeOnMainThread(Render);

    private void Render()
    {
        _zones.Children.Clear();
        if (App.Current.Family.Current is not { } family)
            return;
        if (family.VarZones.Count == 0)
            _zones.Add(Ui.Card(Ui.Body("아직 안심 구역이 없습니다. 집이나 학교를 추가해 보세요.")));
        foreach (var zone in family.VarZones)
        {
            var name = new Label { Text = zone.VarName, FontSize = 18, FontAttributes = FontAttributes.Bold, TextColor = Ui.Text };
            var radius = new Label { Text = $"반경 {zone.VarRadius}m", FontSize = 14, TextColor = Ui.SubText };
            var row = new Grid { ColumnDefinitions = { new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Auto) } };
            row.Add(new VerticalStackLayout { Spacing = 2, Children = { name, radius } }, 0);
            row.Add(Ui.DangerButton("지우기", () => DeleteAsync(zone)), 1);
            _zones.Add(Ui.Card(row));
        }
    }

    private static async Task DeleteAsync(SAFE_ZONE zone)
    {
        if (!await Ui.ConfirmAsync("안심 구역 지우기", $"'{zone.VarName}'을(를) 지울까요? 더는 알림이 오지 않습니다.", "지우기"))
            return;
        var result = await App.Current.Family.DeleteZoneAsync(zone.VarZoneId);
        if (result != SAFE_RESULT.SafeOk)
            await Ui.AlertAsync(FamilyService.Describe(result));
    }
}
