#nullable disable
using System;
using System.Security.Cryptography;
using Microsoft.Maui.Storage;

/// <summary>
/// 게스트 로그인에 쓰는 이 기기의 정보. CCApp, GWPM, SAFE, SJS_OMOK, 성경 퀴즈가 같은 파일을 쓴다.
/// HUB 는 채널(앱) + 기기 ID + 기기 키가 같으면 같은 게스트 계정으로 본다.
/// </summary>
public static class GuestDevice
{
    /// <summary>게스트로 로그인 중일 때 앱이 계정 ID 자리에 적어 두는 값</summary>
    public const string Uid = "guest";

    private const string TokenPrefix = "guest:";    // HUB 의 HubPackets_Account.cpp 와 같아야 한다
    private const string IdKey = "guest_machine_id";
    private const string SecretKey = "guest_device_key";

    /// <summary>LOGIN_REQ.var_token 에 구글 ID 토큰 대신 넣는 값. 로그인 비밀번호와 같으므로 화면이나 로그에 남기지 않는다.</summary>
    public static string LoginToken => TokenPrefix + Saved(SecretKey, DeviceSecret);

    /// <summary>LOGIN_REQ.var_machine_id. 안드로이드는 ANDROID_ID, 다른 플랫폼은 설치할 때마다 새로 만든 ID</summary>
    public static string MachineId
    {
        get
        {
#if ANDROID
            string id = Android.Provider.Settings.Secure.GetString(
                Android.App.Application.Context.ContentResolver, Android.Provider.Settings.Secure.AndroidId);
            if (!string.IsNullOrEmpty(id))
                return id;
#endif
            return Saved(IdKey, () => null);
        }
    }

    private static string Saved(string key, Func<string> create)
    {
        string value = Preferences.Default.Get(key, "");
        if (string.IsNullOrEmpty(value))
        {
            value = create() ?? Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
            Preferences.Default.Set(key, value);
        }
        return value;
    }

    // 앱을 지웠다 다시 깔아도 같은 값이 나오도록 DRM 기기 ID 로 만든다. 지원하지 않는 기기는 null (설치할 때마다 새 키).
    private static string DeviceSecret()
    {
#if ANDROID
        try
        {
            using var widevine = Java.Util.UUID.FromString("edef8ba9-79d6-4ace-a3c8-27dcd51d21ed");
            using var drm = new Android.Media.MediaDrm(widevine);
            byte[] id = drm.GetPropertyByteArray(Android.Media.MediaDrm.PropertyDeviceUniqueId);
            if (id is { Length: >= 16 })
            {
                byte[] app = System.Text.Encoding.UTF8.GetBytes(Android.App.Application.Context.PackageName + ":");
                return Convert.ToHexString(SHA256.HashData([.. app, .. id]));
            }
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceWarning("Device key from DRM is unavailable: {0}", ex.GetType().Name);
        }
#endif
        return null;
    }
}
