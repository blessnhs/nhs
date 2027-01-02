using SafeFamily.Network;

namespace SafeFamily.Views;

/// <summary>지도를 움직여 가운데를 맞추고 이름과 반경을 정해 안심 구역을 추가한다.</summary>
public sealed class ZoneEditPage : ContentPage
{
    private const int MinRadius = 100;
    private const int MaxRadius = 1000;
    private const int RadiusStep = 50;
    private const double MinZoom = 14;     // 이보다 멀리서 보면 어디를 골랐는지 알기 어렵다

    private readonly MapView _map = new();
    private readonly Entry _address = new() { Placeholder = "주소나 장소 이름", FontSize = 16, TextColor = Ui.Text, ReturnType = ReturnType.Search };
    private readonly Entry _name = new() { Placeholder = "이름 (예: 집, 학교)", FontSize = 18, MaxLength = 20, TextColor = Ui.Text };
    private readonly Label _radiusText = new() { FontSize = 16, TextColor = Ui.Text };
    private int _radius = 200;

    public ZoneEditPage()
    {
        BackgroundColor = Ui.Background;
        var search = new Grid { ColumnSpacing = 8, ColumnDefinitions = { new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Auto) } };
        search.Add(_address, 0);
        search.Add(Ui.SubButton("찾기", FindAsync), 1);
        _address.Completed += async (_, _) => await FindAsync();

        var slider = new Slider { Minimum = MinRadius, Maximum = MaxRadius, Value = _radius, MinimumTrackColor = Ui.Primary, ThumbColor = Ui.Primary };
        slider.ValueChanged += (_, e) => SetRadius((int)Math.Round(e.NewValue / RadiusStep) * RadiusStep);

        var buttons = new Grid { ColumnSpacing = 8, ColumnDefinitions = { new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Star) } };
        buttons.Add(Ui.SubButton("취소", () => Navigation.PopModalAsync()), 0);
        buttons.Add(Ui.PrimaryButton("저장", SaveAsync), 1);

        var layout = new Grid { RowDefinitions = { new RowDefinition(GridLength.Auto), new RowDefinition(GridLength.Star), new RowDefinition(GridLength.Auto) } };
        layout.Add(new VerticalStackLayout { Padding = new Thickness(16, 12), Spacing = 4, Children = { search, Ui.Body("지도를 움직여 원의 가운데를 맞추세요.") } }, 0, 0);
        layout.Add(_map, 0, 1);
        layout.Add(new VerticalStackLayout { Padding = 16, Spacing = 10, Children = { _name, _radiusText, slider, buttons } }, 0, 2);
        Content = layout;

        // 자녀가 있는 곳에서 시작한다. 위치를 모르면 전국 지도에서 찾는다.
        var child = App.Current.Family.Current?.VarMembers.FirstOrDefault(MapView.HasPlace);
        _map.StartPicking(child?.VarLocation.VarLatitude, child?.VarLocation.VarLongitude);
        SetRadius(_radius);
    }

    private void SetRadius(int radius)
    {
        _radius = radius;
        _radiusText.Text = $"반경 {radius}m";
        _map.SetPickRadius(radius);
    }

    private async Task FindAsync()
    {
        var text = _address.Text?.Trim() ?? "";
        if (text.Length == 0)
            return;
        Location? found = null;
        try
        {
            found = (await Geocoding.Default.GetLocationsAsync(text)).FirstOrDefault();
        }
        catch (Exception ex) when (ex is Java.IO.IOException or IOException or FeatureNotSupportedException)
        {
            System.Diagnostics.Trace.TraceWarning("Address search failed: {0}", ex.GetType().Name);
        }
        if (found == null)
            await Ui.AlertAsync("그 주소를 찾지 못했습니다. 다르게 입력하거나 지도를 직접 움직여 주세요.");
        else
            _map.MovePick(found.Latitude, found.Longitude);
    }

    private async Task SaveAsync()
    {
        var name = _name.Text?.Trim() ?? "";
        if (name.Length == 0)
        {
            await Ui.AlertAsync("안심 구역의 이름을 입력해 주세요.");
            return;
        }
        if (await _map.GetPickAsync() is not { } pick)
        {
            await Ui.AlertAsync("지도를 아직 불러오지 못했습니다. 잠시 뒤 다시 시도해 주세요.");
            return;
        }
        if (pick.Zoom < MinZoom)
        {
            await Ui.AlertAsync("지도를 더 확대해서 위치를 정확히 맞춰 주세요.");
            return;
        }

        var result = await App.Current.Family.AddZoneAsync(new SAFE_ZONE
        {
            VarName = name,
            VarLatitude = pick.Latitude,
            VarLongitude = pick.Longitude,
            VarRadius = _radius,
        });
        if (result == SAFE_RESULT.SafeOk)
            await Navigation.PopModalAsync();
        else
            await Ui.AlertAsync(FamilyService.Describe(result));
    }
}
