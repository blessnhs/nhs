using System.Reflection;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Android.OS;
using AndroidX.Core.Content;
using AndroidX.Credentials;
using Google.Android.Libraries.Identity.GoogleId;

namespace Antioch;

internal static class GoogleSignIn
{
    public static async Task<(string Subject, string Token, long Expires, string PictureUri)> RequestAsync(CancellationToken lifetime = default)
    {
        var activity = Platform.CurrentActivity ?? throw new InvalidOperationException("No active Android window.");
        var clientId = typeof(GoogleSignIn).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>();
        string audience = null;
        foreach (var entry in clientId)
            if (entry.Key == "GoogleWebClientId")
                audience = entry.Value;

        if (string.IsNullOrWhiteSpace(audience))
            throw new InvalidOperationException("The Google web client ID is not configured.");

        var manager = CredentialManager.Create(activity);
        var executor = ContextCompat.GetMainExecutor(activity);
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(lifetime);
        timeout.CancelAfter(TimeSpan.FromMinutes(2));
        var option = new GetSignInWithGoogleOption.Builder(audience).Build();
        GetCredentialResponse response;
        try
        {
            try
            {
                response = await RequestCredentialAsync(activity, manager, executor, option, timeout.Token);
            }
            catch (CredentialFailure ex) when (ex.RetryWithAccountPicker)
            {
                var picker = new GetGoogleIdOption.Builder()
                    .SetServerClientId(audience)
                    .SetFilterByAuthorizedAccounts(false)
                    .SetAutoSelectEnabled(false)
                    .Build();
                response = await RequestCredentialAsync(activity, manager, executor, picker, timeout.Token);
            }
        }
        catch (System.OperationCanceledException) when (timeout.IsCancellationRequested && !lifetime.IsCancellationRequested)
        {
            throw new TimeoutException("Google sign-in timed out.");
        }

        if (response.Credential is not CustomCredential credential ||
            credential.Type != GoogleIdTokenCredential.TypeGoogleIdTokenCredential)
            throw new InvalidOperationException("The sign-in provider did not return a Google ID token.");

        string idToken = GoogleIdTokenCredential.CreateFrom(credential.Data).IdToken;
        string[] parts = idToken.Split('.');
        if (parts.Length != 3)
            throw new FormatException("Invalid Google ID token.");

        string claims = parts[1].Replace('-', '+').Replace('_', '/');
        claims = claims.PadRight((claims.Length + 3) / 4 * 4, '=');
        using var json = JsonDocument.Parse(Convert.FromBase64String(claims));
        var payload = json.RootElement;
        string subject = payload.GetProperty("sub").GetString();
        long expiry = payload.GetProperty("exp").GetInt64();
        if (string.IsNullOrWhiteSpace(subject) || expiry <= DateTimeOffset.UtcNow.ToUnixTimeSeconds())
            throw new FormatException("The Google ID token has expired or has no subject.");

        string pictureUri = payload.TryGetProperty("picture", out var picture) &&
            picture.ValueKind == JsonValueKind.String ? picture.GetString() : null;
        return (subject, idToken, expiry, pictureUri);
    }

    private static async Task<GetCredentialResponse> RequestCredentialAsync(
        Android.App.Activity activity, ICredentialManager manager, Java.Util.Concurrent.IExecutor executor,
        CredentialOption option, CancellationToken token)
    {
        using var signal = new CancellationSignal();
        using var registration = token.Register(signal.Cancel);
        using var callback = new CredentialCallback();
        var request = new GetCredentialRequest.Builder().AddCredentialOption(option).Build();
        manager.GetCredentialAsync(activity, request, signal, executor, callback);
        var result = await callback.Completion.Task.WaitAsync(token);
        return result as GetCredentialResponse ??
            throw new InvalidOperationException("The sign-in provider returned an unexpected result.");
    }

    private sealed class CredentialCallback : Java.Lang.Object, ICredentialManagerCallback
    {
        public TaskCompletionSource<Java.Lang.Object> Completion { get; } =
            new(TaskCreationOptions.RunContinuationsAsynchronously);

        public void OnResult(Java.Lang.Object result) => Completion.TrySetResult(result);

        public void OnError(Java.Lang.Object error)
        {
            string type = error?.Class?.Name ?? "";
            string detail = error?.ToString() ?? "";
            bool reauthFailed = detail.Contains("Account reauth failed", StringComparison.OrdinalIgnoreCase);
            bool noCredential = type.EndsWith(".NoCredentialException", StringComparison.Ordinal);

            if (!reauthFailed && type.EndsWith(".GetCredentialCancellationException", StringComparison.Ordinal))
            {
                Completion.TrySetCanceled();
                return;
            }

            Android.Util.Log.Warn("Antioch.GoogleSignIn",
                $"Credential Manager returned {type}; reauthFailed={reauthFailed}.");
            string message = reauthFailed ? "Google could not verify the selected account."
                : noCredential ? "Google 로그인 정보를 가져오지 못했습니다. 기기의 Google 계정 재인증과 앱의 OAuth 등록을 확인해 주세요."
                : "Google sign-in failed. Verify the Android OAuth registration.";
            Completion.TrySetException(new CredentialFailure(message, reauthFailed || noCredential));
        }
    }

    internal sealed class CredentialFailure(string message, bool retryWithAccountPicker) : Exception(message)
    {
        internal bool RetryWithAccountPicker { get; } = retryWithAccountPicker;
    }
}
