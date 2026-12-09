using System;
using System.Threading;
using System.Threading.Tasks;
using Android.App;
using Android.Content;
using Google.Android.Gms.Ads;
using Google.Android.Gms.Ads.Interstitial;
using Android.Util;

namespace CCA.Droid
{
    /// <summary>
    /// Google AdMob SDK 초기화 및 앱 최초 실행 시 로그인 전 전면 동영상 광고(Interstitial Video) 로더/표시기.
    /// 오프라인·광고 미충전·타임아웃 시 로그인 흐름을 절대 막지 않고 즉시 진행한다.
    /// </summary>
    public static class AdMobService
    {
        private const string Tag = "CCA.AdMob";

        private static int initialized;
        private static int startupFlowStarted;
        private static volatile bool startupAdPendingOrShowing;
        private static TaskCompletionSource<InterstitialAd> preloadedAdTcs;
        private static readonly object syncLock = new();

        public static bool IsStartupAdPendingOrShowing => startupAdPendingOrShowing;

        public static void Initialize(Context context)
        {
            if (context == null)
                return;
            if (Interlocked.Exchange(ref initialized, 1) != 0)
                return;

            try
            {
                MobileAds.Initialize(context.ApplicationContext);
                Log.Info(Tag, $"MobileAds initialized (useTestAds={AdMobConfig.UseTestAds})");
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"MobileAds.Initialize failed: {ex.Message}");
                ErrorReporter.Report("AdMobInit", ex);
            }
        }

        public static void PreloadStartupAd(Context context)
        {
            if (context == null || !AdMobConfig.ShouldShowAds || User.AutoStartCameraMode)
                return;

            Initialize(context);

            TaskCompletionSource<InterstitialAd> tcs;
            lock (syncLock)
            {
                if (preloadedAdTcs != null)
                    return;
                tcs = new TaskCompletionSource<InterstitialAd>(TaskCreationOptions.RunContinuationsAsynchronously);
                preloadedAdTcs = tcs;
            }

            try
            {
                string unitId = AdMobConfig.StartupInterstitialAdUnitId;
                var request = new AdRequest.Builder().Build();
                InterstitialAd.Load(context.ApplicationContext, unitId, request, new StartupLoadCallback(tcs));
                Log.Info(Tag, $"Preloading startup interstitial video ad ({unitId})");
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"PreloadStartupAd failed: {ex.Message}");
                tcs.TrySetResult(null);
            }
        }

        /// <summary>
        /// 앱 최초 실행 시 로그인 전에 전면 동영상 광고를 최대 1회 표시하고,
        /// 닫히거나 타임아웃/실패하면 즉시 반환한다.
        /// </summary>
        public static async Task ShowStartupAdBeforeLoginAsync(Activity activity, int maxWaitMs = 4500)
        {
            if (activity == null || activity.IsFinishing || activity.IsDestroyed)
                return;
            if (!AdMobConfig.ShouldShowAds || User.AutoStartCameraMode)
                return;
            if (Interlocked.Exchange(ref startupFlowStarted, 1) != 0)
                return;

            startupAdPendingOrShowing = true;
            try
            {
                PreloadStartupAd(activity);

                TaskCompletionSource<InterstitialAd> tcs;
                lock (syncLock)
                {
                    tcs = preloadedAdTcs;
                }

                if (tcs == null)
                    return;

                var completed = await Task.WhenAny(tcs.Task, Task.Delay(maxWaitMs));
                if (completed != tcs.Task)
                {
                    Log.Info(Tag, $"Startup ad timed out after {maxWaitMs}ms; proceeding to login.");
                    return;
                }

                var ad = await tcs.Task;
                if (ad == null || activity.IsFinishing || activity.IsDestroyed)
                    return;

                var dismissedTcs = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
                activity.RunOnUiThread(() =>
                {
                    try
                    {
                        if (activity.IsFinishing || activity.IsDestroyed)
                        {
                            dismissedTcs.TrySetResult(false);
                            return;
                        }

                        ad.FullScreenContentCallback = new StartupFullScreenCallback(dismissedTcs);
                        ad.Show(activity);
                        Log.Info(Tag, "Startup interstitial video ad shown before login.");
                    }
                    catch (Exception ex)
                    {
                        Log.Warn(Tag, $"Startup ad Show failed: {ex.Message}");
                        dismissedTcs.TrySetResult(false);
                    }
                });

                // 안전망: 최악의 경우에도 최대 90초 후에는 로그인 흐름 복귀
                await Task.WhenAny(dismissedTcs.Task, Task.Delay(TimeSpan.FromSeconds(90)));
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"ShowStartupAdBeforeLoginAsync exception: {ex.Message}");
            }
            finally
            {
                startupAdPendingOrShowing = false;
            }
        }

        private sealed class StartupLoadCallback : InterstitialAdLoadCallback
        {
            private readonly TaskCompletionSource<InterstitialAd> tcs;

            public StartupLoadCallback(TaskCompletionSource<InterstitialAd> tcs)
            {
                this.tcs = tcs;
            }

            public override void OnAdLoaded(InterstitialAd ad)
            {
                Log.Info(Tag, "Startup interstitial video ad loaded.");
                tcs.TrySetResult(ad);
            }

            public override void OnAdFailedToLoad(LoadAdError error)
            {
                Log.Warn(Tag, $"Startup interstitial ad failed to load: {error?.Code} {error?.Message}");
                tcs.TrySetResult(null);
            }
        }

        private sealed class StartupFullScreenCallback : FullScreenContentCallback
        {
            private readonly TaskCompletionSource<bool> dismissedTcs;

            public StartupFullScreenCallback(TaskCompletionSource<bool> dismissedTcs)
            {
                this.dismissedTcs = dismissedTcs;
            }

            public override void OnAdDismissedFullScreenContent()
            {
                Log.Info(Tag, "Startup interstitial ad dismissed by user.");
                dismissedTcs.TrySetResult(true);
            }

            public override void OnAdFailedToShowFullScreenContent(AdError error)
            {
                Log.Warn(Tag, $"Startup interstitial ad failed to show: {error?.Code} {error?.Message}");
                dismissedTcs.TrySetResult(false);
            }
        }
    }
}
