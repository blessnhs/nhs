using Android.App;
using Android.Util;
using Google.Android.Gms.Ads;
using Google.Android.Gms.Ads.Rewarded;

namespace CCA.Droid;

/// <summary>Loads and displays an AdMob rewarded ad, returning true only after the SDK grants its reward.</summary>
public static class RewardedAdService
{
    private const string Tag = "CCA.RewardedAd";
    private static int showing;

    public static async Task<bool> ShowAsync(Activity activity)
    {
        if (activity == null || Interlocked.Exchange(ref showing, 1) != 0)
            return false;

        try
        {
            var ad = await LoadAsync(activity);
            if (ad == null)
                return false;

            var earned = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
            ad.Show(activity, new EarnedRewardListener(() => earned.TrySetResult(true)));
            return await earned.Task.WaitAsync(TimeSpan.FromMinutes(5));
        }
        catch (Exception ex)
        {
            Log.Warn(Tag, $"Rewarded ad failed: {ex.Message}");
            return false;
        }
        finally
        {
            Interlocked.Exchange(ref showing, 0);
        }
    }

    private static Task<RewardedAd> LoadAsync(Activity activity)
    {
        var completion = new TaskCompletionSource<RewardedAd>(TaskCreationOptions.RunContinuationsAsynchronously);
        RewardedAd.Load(activity, AdMobConfig.RewardedAdUnitId, new AdRequest.Builder().Build(),
            new RewardedLoadCallback(completion));
        return completion.Task.WaitAsync(TimeSpan.FromSeconds(30));
    }

    private sealed class RewardedLoadCallback(TaskCompletionSource<RewardedAd> completion) : RewardedAdLoadCallback
    {
        public override void OnAdLoaded(RewardedAd ad) => completion.TrySetResult(ad);
        public override void OnAdFailedToLoad(LoadAdError error)
        {
            Log.Warn(Tag, $"Load failed: {error}");
            completion.TrySetResult(null);
        }
    }

    private sealed class EarnedRewardListener(Action grant) : Java.Lang.Object, IOnUserEarnedRewardListener
    {
        public void OnUserEarnedReward(IRewardItem reward)
        {
            Log.Info(Tag, $"Reward earned: {reward.Amount} {reward.Type}");
            grant();
        }
    }
}
