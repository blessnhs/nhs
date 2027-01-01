using Android.OS;
using AndroidX.Core.Content;
using AndroidX.Credentials;
using Google.Android.Libraries.Identity.GoogleId;

namespace SafeFamily;

/// <summary>구글 계정으로 로그인해 HUB 에 보낼 ID 토큰을 받는다.</summary>
public static class GoogleSignIn
{
    // HUB 의 Hub.ini [SAFE] GOOGLE_CLIENT_ID 와 같아야 한다. (구글 콘솔의 "웹 애플리케이션" 클라이언트 ID)
    private const string WebClientId = "926850429943-envuu4ga9i133mbaq5hd77g1b9bdcrj5.apps.googleusercontent.com";

    /// <returns>ID 토큰. 사용자가 취소하면 null</returns>
    public static async Task<string?> RequestIdTokenAsync()
    {
        var activity = Platform.CurrentActivity ?? throw new InvalidOperationException("화면이 준비되지 않았습니다.");
        using var timeout = new CancellationTokenSource(TimeSpan.FromMinutes(2));
        using var cancellation = new CancellationSignal();
        using var registration = timeout.Token.Register(cancellation.Cancel);
        using var callback = new Callback();

        var request = new GetCredentialRequest.Builder()
            .AddCredentialOption(new GetSignInWithGoogleOption.Builder(WebClientId).Build())
            .Build();
        CredentialManager.Create(activity).GetCredentialAsync(
            activity, request, cancellation, ContextCompat.GetMainExecutor(activity)!, callback);

        try
        {
            var result = await callback.Completion.WaitAsync(timeout.Token);
            if (result is GetCredentialResponse { Credential: CustomCredential credential } &&
                credential.Type == GoogleIdTokenCredential.TypeGoogleIdTokenCredential)
                return GoogleIdTokenCredential.CreateFrom(credential.Data).IdToken;
            throw new InvalidOperationException("구글 로그인 응답을 읽지 못했습니다.");
        }
        catch (System.OperationCanceledException)
        {
            return null;
        }
    }

    /// <summary>다음 로그인 때 계정을 다시 고르게 한다. 실패해도 로그아웃은 계속한다.</summary>
    public static void ForgetAccount()
    {
        if (Platform.CurrentActivity is not { } activity)
            return;
        CredentialManager.Create(activity).ClearCredentialStateAsync(
            new ClearCredentialStateRequest(), null, ContextCompat.GetMainExecutor(activity)!, new Callback());
    }

    private sealed class Callback : Java.Lang.Object, ICredentialManagerCallback
    {
        private readonly TaskCompletionSource<Java.Lang.Object?> _result = new(TaskCreationOptions.RunContinuationsAsynchronously);

        public Task<Java.Lang.Object?> Completion => _result.Task;

        public void OnResult(Java.Lang.Object? value) => _result.TrySetResult(value);

        public void OnError(Java.Lang.Object? error)
        {
            string type = error?.Class?.Name ?? "";
            string detail = error?.ToString() ?? "";
            Android.Util.Log.Warn("SafeFamily", $"Google sign-in error: {type}");

            if (type.EndsWith(".GetCredentialCancellationException", StringComparison.Ordinal) &&
                !detail.Contains("Account reauth failed", StringComparison.OrdinalIgnoreCase))
                _result.TrySetCanceled();
            else
                _result.TrySetException(new InvalidOperationException(
                    "구글 로그인에 실패했습니다. 기기의 구글 계정과 앱의 OAuth 등록을 확인해 주세요."));
        }
    }
}
