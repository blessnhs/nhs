using System.Text.Json;

namespace SafeFamily.Views;

/// <summary>자녀의 마지막 위치를 보여 주는 지도. 그림은 Resources/Raw/map.html(Leaflet)이 그린다.</summary>
public sealed class MapView : WebView
{
    private string? _children;
    private bool _loaded;

    public MapView()
    {
        // 지도 서버(OpenStreetMap)는 어떤 앱이 쓰는지 밝히도록 요구한다.
        UserAgent = $"SafeFamily/{AppInfo.Current.VersionString} ({AppInfo.Current.PackageName})";
        Source = "map.html";
        Navigated += (_, e) =>
        {
            _loaded = e.Result == WebNavigationResult.Success;
            Draw();
        };
        Navigating += (_, e) =>
        {
            // 저작권 링크를 누르면 지도 대신 브라우저에서 연다.
            if (e.Url.StartsWith("http", StringComparison.OrdinalIgnoreCase))
            {
                e.Cancel = true;
                _ = Browser.Default.OpenAsync(e.Url);
            }
        };
    }

    public static bool HasPlace(SAFE_MEMBER member) => member.VarLocation is { HasVarLatitude: true, HasVarLongitude: true };

    public void Show(IEnumerable<SAFE_MEMBER> children)
    {
        // 이름에 따옴표 등이 있어도 스크립트가 깨지지 않게 base64 로 넘긴다.
        var json = JsonSerializer.SerializeToUtf8Bytes(children.Where(HasPlace).Select(m => new Dictionary<string, object>
        {
            ["id"] = m.VarIndex,
            ["name"] = m.VarName,
            ["lat"] = m.VarLocation.VarLatitude,
            ["lng"] = m.VarLocation.VarLongitude,
            ["accuracy"] = m.VarLocation.VarAccuracy,
            ["on"] = m.VarLocation.VarState == SAFE_LOCATION_STATE.SafeLocationOn,
        }));
        _children = Convert.ToBase64String(json);
        Draw();
    }

    public void Focus(SAFE_MEMBER member)
    {
        if (_loaded)
            _ = EvaluateJavaScriptAsync($"focusChild({member.VarIndex})");
    }

    private void Draw()
    {
        if (_loaded && _children != null)
            _ = EvaluateJavaScriptAsync($"showChildren('{_children}')");
    }
}
