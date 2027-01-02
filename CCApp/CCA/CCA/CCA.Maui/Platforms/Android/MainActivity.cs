using System;
using System.Collections.Generic;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Android;
using Android.App;
using Android.Content;
using Android.Content.PM;
using Android.OS;
using Android.Runtime;
using Android.Views;
using AndroidX.Core.Content;
using AndroidX.Credentials;
using DependencyHelper.Droid;
using Google.Android.Libraries.Identity.GoogleId;
using Microsoft.Maui.Controls;

namespace CCA.Droid
{

    [Activity(Label = "CCA", Icon = "@mipmap/icon", RoundIcon = "@mipmap/icon_round", Theme = "@style/Maui.MainTheme", MainLauncher = true, Exported = true, ConfigurationChanges = ConfigChanges.ScreenSize | ConfigChanges.Orientation | ConfigChanges.UiMode | ConfigChanges.ScreenLayout | ConfigChanges.SmallestScreenSize, ScreenOrientation = ScreenOrientation.UserPortrait)]
    public class MainActivity : MauiAppCompatActivity
    {
        // (2026-12-02 제거) CPU/WiFi WakeLock: 앱은 KeepScreenOn 으로 항상 화면이 켜진 포그라운드에서만
        // 카메라를 쓸 수 있으므로(안드로이드 9+ 백그라운드 카메라 금지) 화면 꺼짐 대비 락은 배터리만 소모했다.
        // 또 static 재할당 시 이전 락이 해제되지 않고 남는 문제도 있었다.

        public static Context context;
        public static MainActivity activity;

        public static int BatteryLevel = -1;
        private static int androidExceptionHooked;

        // (2026-12-02 제거) ServiceCamera 포그라운드 서비스: 알림만 띄우고 하는 일이 없었음 (runnable 비어 있음).
        // (2026-12-02 제거) ImageStreamingServer(HTTP 1801 MJPEG): P2P 시청 코드는 주석 처리되어 쓰이지 않고,
        //                  인증 없이 같은 망의 누구나 카메라를 볼 수 있는 리슨 스레드만 상시 돌고 있었음.


        protected override void OnCreate(Bundle savedInstanceState)
        {
            try
            {
                ErrorReporter.InstallGlobalHandlers();
                if (Interlocked.Exchange(ref androidExceptionHooked, 1) == 0)
                {
                    AndroidEnvironment.UnhandledExceptionRaiser += (s, e) =>
                    {
                        if (e.Exception != null)
                            ErrorReporter.Report("AndroidUnhandled", e.Exception, isFatal: true);
                    };
                }

                base.OnCreate(savedInstanceState);
                SupportActionBar?.Hide();

                context = this;
                activity = this;

                AdMobService.Initialize(this);
                GoogleDriveClips.Register(new GoogleDriveClipService());

                Window?.AddFlags(WindowManagerFlags.KeepScreenOn |
                 WindowManagerFlags.DismissKeyguard |
                 WindowManagerFlags.ShowWhenLocked |
                 WindowManagerFlags.TurnScreenOn
                 );

                if (Build.VERSION.SdkInt >= Android.OS.BuildVersionCodes.OMr1)
                {
                    SetShowWhenLocked(true);
                    SetTurnScreenOn(true);
                }
                else
                {
                }




                RequestPermissionsManually();

                BatteryCheckReg();
                CcaFirebaseMessagingService.FetchAndRegisterToken();

                DeviceDisplay.KeepScreenOn = true;
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        private void RefreshBatteryLevel()
        {
            using var filter = new IntentFilter(Intent.ActionBatteryChanged);
            using var battery = RegisterReceiver(null, filter);
            int level = battery?.GetIntExtra(BatteryManager.ExtraLevel, -1) ?? -1;
            int scale = battery?.GetIntExtra(BatteryManager.ExtraScale, -1) ?? -1;
            BatteryLevel = level >= 0 && scale > 0 ? (int)Math.Floor(level * 100D / scale) : -1;
        }

        private void BatteryCheckReg()
        {
            RefreshBatteryLevel();
            Microsoft.Maui.Controls.Application.Current.Dispatcher.StartTimer(TimeSpan.FromSeconds(30), () =>
            {
                if (IsFinishing || IsDestroyed)
                    return false;

                RefreshBatteryLevel();
                return true;
            });
        }

        private const int StartupPermissionsRequestCode = 9002;
        private const int DriveAuthRequestCode = 9015;
        private const string GoogleWebClientId = "926850429943-envuu4ga9i133mbaq5hd77g1b9bdcrj5.apps.googleusercontent.com";
        private CancellationTokenSource signInCancellation;
        private TaskCompletionSource<Intent> driveAuthTcs;
        private bool startupSignInPending;
        private bool loginChoiceOpen;
        private long googleTokenExpiry;
        private long lastRefreshAttemptMs;

        internal Task<Intent> LaunchDriveAuthConsentAsync(PendingIntent pendingIntent)
        {
            var tcs = new TaskCompletionSource<Intent>(TaskCreationOptions.RunContinuationsAsynchronously);
            var prev = Interlocked.Exchange(ref driveAuthTcs, tcs);
            prev?.TrySetResult(null);

            RunOnUiThread(() =>
            {
                try
                {
                    StartIntentSenderForResult(pendingIntent.IntentSender, DriveAuthRequestCode, null, 0, 0, 0);
                }
                catch (Exception ex)
                {
                    if (Interlocked.CompareExchange(ref driveAuthTcs, null, tcs) == tcs)
                        tcs.TrySetException(ex);
                }
            });
            return tcs.Task;
        }

        protected override void OnActivityResult(int requestCode, Result resultCode, Intent data)
        {
            base.OnActivityResult(requestCode, resultCode, data);
            if (requestCode == DriveAuthRequestCode)
            {
                var tcs = Interlocked.Exchange(ref driveAuthTcs, null);
                tcs?.TrySetResult(resultCode == Result.Ok ? data : null);
            }
        }

        public override void OnRequestPermissionsResult(int requestCode, string[] permissions, [GeneratedEnum] Permission[] grantResults)
        {
            base.OnRequestPermissionsResult(requestCode, permissions, grantResults);
            if (requestCode == StartupPermissionsRequestCode)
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
            ShowLoginChoice(false);
        }

        public void SwitchAccount()
        {
            RunOnUiThread(() => ShowLoginChoice(true));
        }

        private void ShowLoginChoice(bool switchAccount)
        {
            if (signInCancellation != null || loginChoiceOpen || IsFinishing || IsDestroyed)
                return;

            loginChoiceOpen = true;
            var dialog = new AlertDialog.Builder(this)
                .SetTitle("로그인")
                .SetMessage("게스트는 Google 계정 없이 바로 쓸 수 있지만, 이 휴대폰에서 등록한 카메라만 볼 수 있습니다.\n\n" +
                    "카메라 휴대폰과 보는 휴대폰을 따로 쓰려면 같은 Google 계정으로 로그인하세요.\n\n" +
                    "게스트와 Google 계정의 카메라 목록은 서로 이어지지 않습니다.")
                .SetPositiveButton("Google로 로그인", (_, _) => { _ = SignInAsync(switchAccount); })
                .SetNegativeButton("게스트로 시작", (_, _) => StartGuest())
                .Create();
            dialog.DismissEvent += (_, _) => loginChoiceOpen = false;
            dialog.Show();
        }

        // 이 기기의 게스트 계정으로 접속한다. 같은 기기면 전에 쓰던 게스트 계정이 이어진다.
        private void StartGuest()
        {
            if (signInCancellation != null)
                return;

            NetProcess.IsActivate = false;
            User.ClearSavedSession();
            Interlocked.Exchange(ref googleTokenExpiry, 0);
            NetProcess.client.ClearSocket();

            User.Token = GuestDevice.LoginToken;
            User.Uid = GuestDevice.Uid;
            User.isSwitching = false;
            CcaFirebaseMessagingService.FetchAndRegisterToken();
            NetProcess.ResetReconnectBackoff();
            NetProcess.IsActivate = true;
        }

        internal void RestartGuestAfterSessionInvalid()
        {
            RunOnUiThread(() =>
            {
                if (!IsFinishing && !IsDestroyed)
                    StartGuest();
            });
        }

        internal void ClearGoogleCredentialAfterAccountDelete()
        {
            Interlocked.Exchange(ref googleTokenExpiry, 0);
            RunOnUiThread(async () =>
            {
                try
                {
                    if (IsFinishing || IsDestroyed)
                        return;
                    using var cancellation = new CancellationSignal();
                    var manager = CredentialManager.Create(this);
                    var executor = ContextCompat.GetMainExecutor(this);
                    var clearCallback = new CredentialCallback();
                    manager.ClearCredentialStateAsync(new ClearCredentialStateRequest(), cancellation, executor, clearCallback);
                    await clearCallback.Completion.WaitAsync(TimeSpan.FromSeconds(3));
                }
                catch
                {
                }
            });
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
                ShowLoginChoice(false);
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
                        Android.Util.Log.Warn("CCA.GoogleSignIn", $"ClearCredentialState ignored: {clearEx.Message}");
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
                    Android.Util.Log.Warn("CCA.GoogleSignIn", "SIWG returned [16] Account reauth failed; retrying with GetGoogleIdOption.");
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

                User.ProfileUrl = google.ProfilePictureUri?.ToString();
                User.Uid = subject;
                User.Token = google.IdToken;
                User.Name = google.DisplayName ?? "";
                User.EMail = google.Id ?? "";
                User.isSwitching = false;
                NetProcess.ResetReconnectBackoff();
                NetProcess.IsActivate = true;
                Android.Util.Log.Info("CCA.GoogleSignIn", $"Google sign-in succeeded ({User.EMail}).");
                Android.Widget.Toast.MakeText(this, $"구글 인증 완료 ({User.EMail}), 서버 연결 중...", Android.Widget.ToastLength.Short)?.Show();
            }
            catch (System.OperationCanceledException ex)
            {
                Android.Util.Log.Warn("CCA.GoogleSignIn", $"Google sign-in canceled: {ex.Message}");
                ErrorReporter.Report("GoogleSignIn", ex, $"Canceled (switch={switchAccount}, refresh={refresh})");
                Android.Widget.Toast.MakeText(this, $"구글 로그인 취소됨: {ex.Message}", Android.Widget.ToastLength.Long)?.Show();
            }
            catch (Exception ex)
            {
                Android.Util.Log.Warn("CCA.GoogleSignIn", $"Google sign-in failed ({ex.GetType().Name}): {ex.Message}");
                ErrorReporter.Report("GoogleSignIn", ex, $"Failed (switch={switchAccount}, refresh={refresh})");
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

        // Credential Manager's Id is the email. HUB login still expects the Google subject.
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
                Android.Util.Log.Warn("CCA.GoogleSignIn", $"Credential Manager error: {errorType} - {errorMessage}");

                if (errorType == "androidx.credentials.exceptions.GetCredentialCancellationException")
                {
                    result.TrySetException(new System.OperationCanceledException(
                        string.IsNullOrWhiteSpace(errorMessage) ? "GetCredentialCancellationException" : errorMessage));
                    return;
                }

                result.TrySetException(new InvalidOperationException($"{errorType}: {errorMessage}"));
            }
        }

        // 화면 꺼짐 방지: 팝업/광고/로그인 액티비티 등을 다녀오면 플래그가 풀리는 경우가 있어
        // 화면에 돌아올 때마다 다시 건다.
        public static void KeepScreenAwake(Android.App.Activity act)
        {
            try
            {
                act?.Window?.AddFlags(WindowManagerFlags.KeepScreenOn |
                    WindowManagerFlags.ShowWhenLocked |
                    WindowManagerFlags.TurnScreenOn);
                if (act?.Window?.DecorView != null)
                    act.Window.DecorView.KeepScreenOn = true;
            }
            catch (Exception ex)
            {
                Method_Android.NotificationException(ex);
            }
        }

        protected override void OnResume()
        {
            base.OnResume();
            KeepScreenAwake(this);
        }

        public override void OnWindowFocusChanged(bool hasFocus)
        {
            base.OnWindowFocusChanged(hasFocus);
            if (hasFocus)
            {
                KeepScreenAwake(this);
                StartPendingSignIn();
            }
        }

        protected override void OnDestroy()
        {
            signInCancellation?.Cancel();
            base.OnDestroy();
        }

        private void RequestPermissionsManually()
        {
            var needed = new List<string>();
            if (ContextCompat.CheckSelfPermission(this, Manifest.Permission.RecordAudio) != Permission.Granted)
                needed.Add(Manifest.Permission.RecordAudio);
            if (ContextCompat.CheckSelfPermission(this, Manifest.Permission.Camera) != Permission.Granted)
                needed.Add(Manifest.Permission.Camera);
            if (Build.VERSION.SdkInt >= BuildVersionCodes.Tiramisu &&
                ContextCompat.CheckSelfPermission(this, Manifest.Permission.PostNotifications) != Permission.Granted)
                needed.Add(Manifest.Permission.PostNotifications);

            if (needed.Count == 0)
                QueueStartupSignIn();
            else
                RequestPermissions(needed.ToArray(), StartupPermissionsRequestCode);
        }
    }
}
