using System.Text.Json;

namespace SafeFamily;

/// <summary>HUB 로그인 세션. 토큰이 있으면 구글 로그인 없이 다시 접속할 수 있으므로 암호화 저장소에 둔다.</summary>
public sealed record Session(long Index, string Token, string Email, string Name)
{
    private const string Key = "hub_session";

    public static async Task<Session?> LoadAsync()
    {
        try
        {
            var json = await SecureStorage.Default.GetAsync(Key);
            return string.IsNullOrEmpty(json) ? null : JsonSerializer.Deserialize<Session>(json);
        }
        catch (Exception ex)
        {
            // 기기 잠금 변경 등으로 키가 깨지면 읽을 수 없다. 지우고 다시 로그인하게 한다.
            System.Diagnostics.Trace.TraceWarning("Session load failed: {0}", ex.GetType().Name);
            Clear();
            return null;
        }
    }

    public Task SaveAsync() => SecureStorage.Default.SetAsync(Key, JsonSerializer.Serialize(this));

    public static void Clear() => SecureStorage.Default.Remove(Key);
}
