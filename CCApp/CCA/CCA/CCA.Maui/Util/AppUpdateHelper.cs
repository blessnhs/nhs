using System;
using System.Globalization;
using System.Threading.Tasks;
using DependencyHelper;
using Microsoft.Maui.ApplicationModel;
using Microsoft.Maui.Controls;

namespace CCA
{
    public static class AppUpdateHelper
    {
        public const string PackageId = "com.blessnhs.cca";
        public const string PlayStoreMarketUrl = "market://details?id=" + PackageId;
        public const string PlayStoreWebUrl = "https://play.google.com/store/apps/details?id=" + PackageId;

        private const double VersionEpsilon = 1e-6;

        public static double GetCurrentAppVersion()
        {
            string raw = VersionTracking.CurrentVersion;
            if (TryParseVersion(raw, out double v))
                return v;
            if (TryParseVersion(AppInfo.VersionString, out v))
                return v;
            if (TryParseVersion(AppInfo.BuildString, out v))
                return v;
            return 0;
        }

        public static bool IsUpdateRequired(double serverVersion)
        {
            if (serverVersion <= 0)
                return false;
            double current = GetCurrentAppVersion();
            if (current <= 0)
                return false;
            return current + VersionEpsilon < serverVersion;
        }

        public static async Task OpenGooglePlayUpdatePageAsync()
        {
            try
            {
#if ANDROID
                try
                {
                    bool openedMarket = await Launcher.Default.TryOpenAsync(new Uri(PlayStoreMarketUrl));
                    if (openedMarket)
                        return;
                }
                catch
                {
                }
#endif
                await Browser.Default.OpenAsync(PlayStoreWebUrl, BrowserLaunchMode.SystemPreferred);
            }
            catch (Exception ex)
            {
                ErrorReporter.Report("Update", ex, "OpenGooglePlayUpdatePageAsync");
                DependencyService.Get<MethodExt>()?.ShowToast("Google Play 업데이트 페이지를 열 수 없습니다.");
            }
        }

        private static bool TryParseVersion(string raw, out double value)
        {
            value = 0;
            if (string.IsNullOrWhiteSpace(raw))
                return false;
            return double.TryParse(raw.Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out value);
        }
    }
}
