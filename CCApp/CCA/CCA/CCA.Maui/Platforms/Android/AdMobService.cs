using System;
using System.Threading;
using Android.Content;
using Android.Util;
using Google.Android.Gms.Ads;

namespace CCA.Droid
{
    /// <summary>
    /// Google AdMob SDK 초기화 서비스 (메인 화면 하단 배너 광고용).
    /// </summary>
    public static class AdMobService
    {
        private const string Tag = "CCA.AdMob";
        private static int initialized;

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
    }
}
