using System;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Android.App;
using Android.Content.PM;
using Android.OS;
using Android.Runtime;
using AndroidX.Core.Content;
using AndroidX.Credentials;
using Google.Android.Libraries.Identity.GoogleId;
using Microsoft.Maui.Controls;
using OMOK.Network;

namespace OMOK.Droid;

[Activity(
    Label = "OMOK",
    Icon = "@mipmap/icon",
    RoundIcon = "@mipmap/icon_round",
    Theme = "@style/Maui.MainTheme",
    MainLauncher = true,
    Exported = true,
    ConfigurationChanges = ConfigChanges.ScreenSize | ConfigChanges.Orientation | ConfigChanges.UiMode | ConfigChanges.ScreenLayout | ConfigChanges.SmallestScreenSize,
    ScreenOrientation = ScreenOrientation.UserPortrait)]
public class MainActivity : MauiAppCompatActivity
{
    public static MainActivity activity;

    private const string GoogleWebClientId = "926850429943-envuu4ga9i133mbaq5hd77g1b9bdcrj5.apps.googleusercontent.com";
    private CancellationTokenSource signInCancellation;
    private bool startupSignInPending;
    private long googleTokenExpiry;
    private long lastRefreshAttemptMs;

    protected override void OnCreate(Bundle savedInstanceState)
    {
        base.OnCreate(savedInstanceState);
        SupportActionBar?.Hide();
        activity = this;
        QueueStartupSignIn();
    }

    private void QueueStartupSignIn()
    {
        if (User.TryLoadSavedSession())
        {
            User.isSwitching = false;
            NetProcess.ResetReconnectBackoff();
            NetProcess.IsActivate = true;
            return;
        }

        startupSignInPending = true;
        StartPendingSignIn();
    }

    private void StartPendingSignIn()
    {
        if (!startupSignInPending || !HasWindowFocus)
            return;

        startupSignInPending = false;
        _ = SignInAsync(false);
    }

    public void SwitchGoogleAccount()
    {
        RunOnUiThread(() => { _ = SignInAsync(true); });
    }

    internal bool IsGoogleTokenExpired()
    {
        long exp = Interlocked.Read(ref googleTokenExpiry);
        return exp > 0 && DateTimeOffset.UtcNow.ToUnixTimeSeconds() >= exp - 60;
    }

    internal void StartInteractiveSignInAfterSessionInvalid()
    {
        long now = System.Environment.TickCount64;
        long prev = Interlocked.Read(ref lastRefreshAttemptMs);
        if (prev != 0 && now - prev < 30000)
            return;
        if (Interlocked.CompareExchange(ref lastRefreshAttemptMs, now, prev) != prev)
            return;

        RunOnUiThread(() =>
        {
            if (signInCancellation != null || IsFinishing || IsDestroyed)
                return;
            _ = SignInAsync(false, refresh: false);
        });
    }

    internal void RefreshExpiredGoogleToken()
    {
        long now = System.Environment.TickCount64;
        long prev = Interlocked.Read(ref lastRefreshAttemptMs);
        if (prev != 0 && now - prev < 30000)
            return;
        if (Interlocked.CompareExchange(ref lastRefreshAttemptMs, now, prev) != prev)
            return;

        RunOnUiThread(() =>
        {
            if (signInCancellation != null || IsFinishing || IsDestroyed)
                return;
            _ = SignInAsync(false, refresh: true);
        });
    }

    private async Task SignInAsync(bool switchAccount, bool refresh = false)
    {
        if (signInCancellation != null || IsFinishing || IsDestroyed)
            return;

        using var lifetime = new CancellationTokenSource();
        using var cancellation = new CancellationSignal();
        using var registration = lifetime.Token.Register(cancellation.Cancel);
        signInCancellation = lifetime;
        try
        {
            var manager = CredentialManager.Create(this);
            var executor = ContextCompat.GetMainExecutor(this);
            if (switchAccount)
            {
                NetProcess.IsActivate = false;
                User.isSwitching = true;
                User.ClearSavedSession();
                Interlocked.Exchange(ref googleTokenExpiry, 0);
                NetProcess.client.ClearSocket();

                try
                {
                    var clearCallback = new CredentialCallback();
                    manager.ClearCredentialStateAsync(new ClearCredentialStateRequest(), cancellation, executor, clearCallback);
                    await clearCallback.Completion.WaitAsync(lifetime.Token);
                }
                catch (Exception clearEx)
                {
                    Android.Util.Log.Warn("OMOK.GoogleSignIn", $"ClearCredentialState ignored: {clearEx.Message}");
                }
            }

            if (cancellation.IsCanceled)
                return;

            CredentialOption option = refresh
                ? new GetGoogleIdOption.Builder()
                    .SetServerClientId(GoogleWebClientId)
                    .SetFilterByAuthorizedAccounts(true)
                    .SetAutoSelectEnabled(true)
                    .Build()
                : new GetSignInWithGoogleOption.Builder(GoogleWebClientId).Build();

            Java.Lang.Object rawResponse;
            try
            {
                rawResponse = await RequestGoogleCredentialAsync(manager, executor, option, cancellation, lifetime.Token);
            }
            catch (System.OperationCanceledException ex) when (!refresh &&
                ex.Message.Contains("Account reauth failed", StringComparison.OrdinalIgnoreCase))
            {
                Android.Util.Log.Warn("OMOK.GoogleSignIn", "SIWG returned [16] Account reauth failed; retrying with GetGoogleIdOption.");
                var fallbackOption = new GetGoogleIdOption.Builder()
                    .SetServerClientId(GoogleWebClientId)
                    .SetFilterByAuthorizedAccounts(false)
                    .SetAutoSelectEnabled(false)
                    .Build();
                rawResponse = await RequestGoogleCredentialAsync(manager, executor, fallbackOption, cancellation, lifetime.Token);
            }

            if (rawResponse is not GetCredentialResponse response ||
                response.Credential is not CustomCredential credential ||
                credential.Type != GoogleIdTokenCredential.TypeGoogleIdTokenCredential)
            {
                throw new InvalidOperationException("Unexpected Google credential response.");
            }

            if (cancellation.IsCanceled || IsFinishing || IsDestroyed)
                return;

            var google = GoogleIdTokenCredential.CreateFrom(credential.Data);
            var (subject, expiry) = ReadGoogleClaims(google.IdToken);

            if (refresh && !string.IsNullOrEmpty(User.Uid) && !string.Equals(User.Uid, subject, StringComparison.Ordinal))
                return;

            Interlocked.Exchange(ref googleTokenExpiry, expiry);
            Interlocked.Exchange(ref lastRefreshAttemptMs, 0);

            User.myInfo.PhotoPath = google.ProfilePictureUri?.ToString();
            User.Uid = subject;
            User.Token = google.IdToken;
            User.myInfo.NickName = google.DisplayName ?? "";
            User.EMail = google.Id ?? "";
            User.isSwitching = false;
            NetProcess.ResetReconnectBackoff();
            NetProcess.IsActivate = true;

            Android.Util.Log.Info("OMOK.GoogleSignIn", $"Google sign-in succeeded ({User.EMail}).");
            Android.Widget.Toast.MakeText(this, $"구글 인증 완료 ({User.EMail}), 서버 연결 중...", Android.Widget.ToastLength.Short)?.Show();
        }
        catch (System.OperationCanceledException ex)
        {
            Android.Util.Log.Warn("OMOK.GoogleSignIn", $"Google sign-in canceled: {ex.Message}");
            Android.Widget.Toast.MakeText(this, "구글 로그인이 취소되었습니다. 오프라인 AI 대전은 계속 이용할 수 있습니다.", Android.Widget.ToastLength.Short)?.Show();
        }
        catch (Exception ex)
        {
            Android.Util.Log.Warn("OMOK.GoogleSignIn", $"Google sign-in failed ({ex.GetType().Name}): {ex.Message}");
            Android.Widget.Toast.MakeText(this, $"구글 로그인 실패: {ex.Message}", Android.Widget.ToastLength.Long)?.Show();
        }
        finally
        {
            if (switchAccount)
                User.isSwitching = false;
            signInCancellation = null;
        }
    }

    private Task<Java.Lang.Object> RequestGoogleCredentialAsync(
        ICredentialManager manager,
        Java.Util.Concurrent.IExecutor executor,
        CredentialOption option,
        CancellationSignal cancellation,
        CancellationToken token)
    {
        var request = new GetCredentialRequest.Builder()
            .AddCredentialOption(option)
            .Build();
        var callback = new CredentialCallback();
        manager.GetCredentialAsync(this, request, cancellation, executor, callback);
        return callback.Completion.WaitAsync(token);
    }

    private static (string Subject, long Expiry) ReadGoogleClaims(string idToken)
    {
        string[] segments = idToken.Split('.');
        if (segments.Length != 3)
            throw new FormatException("Invalid Google ID token.");

        string payload = segments[1].Replace('-', '+').Replace('_', '/');
        payload = payload.PadRight((payload.Length + 3) / 4 * 4, '=');
        using var token = JsonDocument.Parse(Convert.FromBase64String(payload));
        if (token.RootElement.TryGetProperty("sub", out var claim) &&
            claim.ValueKind == JsonValueKind.String &&
            !string.IsNullOrWhiteSpace(claim.GetString()))
        {
            long expiry = 0;
            if (token.RootElement.TryGetProperty("exp", out var expEl) && expEl.TryGetInt64(out var expVal))
                expiry = expVal;
            return (claim.GetString(), expiry);
        }

        throw new FormatException("Google ID token has no subject.");
    }

    private sealed class CredentialCallback : Java.Lang.Object, ICredentialManagerCallback
    {
        private readonly TaskCompletionSource<Java.Lang.Object> result =
            new(TaskCreationOptions.RunContinuationsAsynchronously);

        public Task<Java.Lang.Object> Completion => result.Task;

        public void OnResult(Java.Lang.Object value) => result.TrySetResult(value);

        public void OnError(Java.Lang.Object error)
        {
            var errorType = error?.Class?.Name ?? "unknown";
            var errorMessage = error?.ToString() ?? "";
            Android.Util.Log.Warn("OMOK.GoogleSignIn", $"Credential Manager error: {errorType} - {errorMessage}");

            if (errorType == "androidx.credentials.exceptions.GetCredentialCancellationException")
            {
                result.TrySetException(new System.OperationCanceledException(
                    string.IsNullOrWhiteSpace(errorMessage) ? "GetCredentialCancellationException" : errorMessage));
                return;
            }

            result.TrySetException(new InvalidOperationException($"{errorType}: {errorMessage}"));
        }
    }

    public override void OnWindowFocusChanged(bool hasFocus)
    {
        base.OnWindowFocusChanged(hasFocus);
        if (hasFocus)
            StartPendingSignIn();
    }

    protected override void OnDestroy()
    {
        signInCancellation?.Cancel();
        base.OnDestroy();
    }
}
