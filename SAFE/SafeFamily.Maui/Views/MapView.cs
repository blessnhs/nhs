using System.Globalization;
using System.Text.Json;

namespace SafeFamily.Views;

/// <summary>자녀의 마지막 위치와 안심 구역을 보여 주거나, 안심 구역의 자리를 고르는 지도. 그림은 Resources/Raw/map.html(Leaflet)이 그린다.</summary>
public sealed class MapView : WebView
{
    private readonly List<string> _waiting = [];    // 지도가 뜨기 전에 부른 것
    private bool _loaded;

    public MapView()
    {
        // 지도 서버(OpenStreetMap)는 어떤 앱이 쓰는지 밝히도록 요구한다.
        UserAgent = $"SafeFamily/{AppInfo.Current.VersionString} ({AppInfo.Current.PackageName})";
        Source = "map.html";
        Navigated += (_, e) =>
        {
            _loaded = e.Result == WebNavigationResult.Success;
            if (!_loaded)
                return;
            foreach (var script in _waiting)
                _ = EvaluateJavaScriptAsync(script);
            _waiting.Clear();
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

    public void Show(IEnumerable<SAFE_MEMBER> children, IEnumerable<SAFE_ZONE> zones)
    {
        _waiting.Clear();   // 아직 안 그린 예전 내용
        Run($"showZones('{Encode(zones.Select(z => new Dictionary<string, object>
        {
            ["name"] = z.VarName,
            ["lat"] = z.VarLatitude,
            ["lng"] = z.VarLongitude,
            ["radius"] = z.VarRadius,
        }))}')");
        Run($"showChildren('{Encode(children.Where(HasPlace).Select(m => new Dictionary<string, object>
        {
            ["id"] = m.VarIndex,
            ["name"] = m.VarName,
            ["lat"] = m.VarLocation.VarLatitude,
            ["lng"] = m.VarLocation.VarLongitude,
            ["accuracy"] = m.VarLocation.VarAccuracy,
            ["on"] = m.VarLocation.VarState == SAFE_LOCATION_STATE.SafeLocationOn,
        }))}')");
    }

    public void Focus(SAFE_MEMBER member)
    {
        if (_loaded)
            _ = EvaluateJavaScriptAsync($"focusChild({member.VarIndex})");
    }

    /// <summary>안심 구역의 자리를 고르기 시작한다. 좌표가 없으면 전국 지도에서 시작한다.</summary>
    public void StartPicking(double? latitude, double? longitude)
    {
        Run("startPicking()");
        if (latitude is { } lat && longitude is { } lng)
            MovePick(lat, lng);
    }

    public void MovePick(double latitude, double longitude) =>
        Run(string.Create(CultureInfo.InvariantCulture, $"movePick({latitude:R},{longitude:R})"));

    public void SetPickRadius(int meters) => Run($"setPickRadius({meters})");

    /// <returns>지도 가운데의 좌표와 확대 정도. 지도가 아직 뜨지 않았으면 null</returns>
    public async Task<(double Latitude, double Longitude, double Zoom)?> GetPickAsync()
    {
        if (!_loaded)
            return null;
        var parts = (await EvaluateJavaScriptAsync("getPick()"))?.Trim('"').Split(' ');
        if (parts is not { Length: 3 })
            return null;
        var numbers = Array.ConvertAll(parts, p => double.Parse(p, CultureInfo.InvariantCulture));
        return (numbers[0], numbers[1], numbers[2]);
    }

    // 이름에 따옴표 등이 있어도 스크립트가 깨지지 않게 base64 로 넘긴다.
    private static string Encode(IEnumerable<Dictionary<string, object>> items) =>
        Convert.ToBase64String(JsonSerializer.SerializeToUtf8Bytes(items));

    private void Run(string script)
    {
        if (_loaded)
            _ = EvaluateJavaScriptAsync(script);
        else
            _waiting.Add(script);
    }
}
