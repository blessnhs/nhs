using System;
using Android.Content;
using Google.Android.Gms.Ads;
using Android.Util;
using Android.Views;
using Android.Widget;
using Microsoft.Maui.Handlers;

namespace CCA.Droid
{
    /// <summary>
    /// CCA.AdBannerView 의 Android 네이티브 핸들러.
    /// 화면 폭에 맞춰 Google AdMob Adaptive Anchored Banner 를 하단에 렌더링한다.
    /// </summary>
    public class AdBannerViewHandler : ViewHandler<AdBannerView, FrameLayout>
    {
        private const string Tag = "CCA.AdBanner";
        private AdView adView;

        public static readonly IPropertyMapper<AdBannerView, AdBannerViewHandler> PropertyMapper =
            new PropertyMapper<AdBannerView, AdBannerViewHandler>(ViewHandler.ViewMapper)
            {
                [nameof(AdBannerView.AdUnitId)] = MapAdUnitId,
            };

        public AdBannerViewHandler() : base(PropertyMapper)
        {
        }

        protected override FrameLayout CreatePlatformView()
        {
            var container = new FrameLayout(Context)
            {
                LayoutParameters = new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MatchParent,
                    ViewGroup.LayoutParams.WrapContent),
            };
            return container;
        }

        protected override void ConnectHandler(FrameLayout platformView)
        {
            base.ConnectHandler(platformView);
            LoadBanner(platformView);
        }

        protected override void DisconnectHandler(FrameLayout platformView)
        {
            try
            {
                adView?.Destroy();
                adView = null;
                platformView?.RemoveAllViews();
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"DisconnectHandler ignored: {ex.Message}");
            }
            base.DisconnectHandler(platformView);
        }

        private static void MapAdUnitId(AdBannerViewHandler handler, AdBannerView view)
        {
            if (handler.PlatformView != null)
                handler.LoadBanner(handler.PlatformView);
        }

        private void LoadBanner(FrameLayout container)
        {
            if (container == null || !AdMobConfig.ShouldShowAds)
                return;

            string unitId = VirtualView?.AdUnitId;
            if (string.IsNullOrWhiteSpace(unitId))
                unitId = AdMobConfig.BannerAdUnitId;

            if (adView != null && string.Equals(adView.AdUnitId, unitId, StringComparison.Ordinal))
                return;

            try
            {
                AdMobService.Initialize(Context);

                if (adView != null)
                {
                    adView.Destroy();
                    adView = null;
                }
                container.RemoveAllViews();

                var size = ComputeAdaptiveBannerSize(Context);
                var banner = new AdView(Context)
                {
                    AdUnitId = unitId,
                    AdSize = size,
                };
                banner.AdListener = new BannerAdListener();

                var lp = new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.WrapContent,
                    ViewGroup.LayoutParams.WrapContent,
                    GravityFlags.CenterHorizontal | GravityFlags.CenterVertical);
                container.AddView(banner, lp);

                var request = new AdRequest.Builder().Build();
                banner.LoadAd(request);
                adView = banner;
                Log.Info(Tag, $"Loading adaptive banner ({size.Width}x{size.Height}dp, unit={unitId})");
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"LoadBanner failed: {ex.Message}");
            }
        }

        private static AdSize ComputeAdaptiveBannerSize(Context context)
        {
            try
            {
                var metrics = context.Resources?.DisplayMetrics;
                if (metrics != null && metrics.Density > 0)
                {
                    int widthDp = (int)Math.Floor(metrics.WidthPixels / metrics.Density) - 16;
                    if (widthDp >= 320)
                        return AdSize.GetCurrentOrientationAnchoredAdaptiveBannerAdSize(context, widthDp);
                }
            }
            catch
            {
            }
            return AdSize.Banner;
        }

        private sealed class BannerAdListener : AdListener
        {
            public override void OnAdLoaded()
            {
                Log.Info(Tag, "Bottom banner ad loaded.");
            }

            public override void OnAdFailedToLoad(LoadAdError error)
            {
                Log.Warn(Tag, $"Bottom banner ad failed to load: {error?.Code} {error?.Message}");
            }
        }
    }
}
