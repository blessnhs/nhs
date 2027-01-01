namespace SafeFamily.Network;

/// <summary>
/// 앱이 믿을 서버 공개키(SPKI)의 SHA-256. 비밀이 아니므로 커밋해도 된다.
/// SAFE/Tls/setup-tls.ps1 이 이 파일을 채운다. 비어 있으면 앱은 서버에 접속하지 않는다.
/// </summary>
public static class ServerPins
{
    public static readonly string[] Sha256 =
    [
        // PINS-BEGIN
        // PINS-END
    ];
}
