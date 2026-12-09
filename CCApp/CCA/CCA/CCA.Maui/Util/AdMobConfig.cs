namespace CCA
{
    /// <summary>
    /// Google AdMob 광고 단위 ID 및 표시 정책 설정.
    /// 정식 출시 시 Google AdMob 콘솔에서 발급받은 앱 ID(AndroidManifest.xml)와
    /// 아래 Prod* 광고 단위 ID를 입력한 뒤 UseTestAds = false 로 전환하세요.
    /// </summary>
    public static class AdMobConfig
    {
        // true: Google 공식 테스트 광고 ID 사용 (개발/실기기 테스트 중 정책 위반 방지)
        // false: 아래 실서비스 광고 단위 ID 사용
        public const bool UseTestAds = true;

        // 테스트 모드(UseTestAds = true)에서는 SubscriptionPlan.ForceUnlockPremiumForTest 가 켜져 있어도
        // 광고 표시 여부를 확인할 수 있도록 강제로 노출한다.
        public const bool ShowAdsInTestMode = true;

        // Google 공식 Android 테스트 광고 단위 ID
        private const string TestBannerAdUnitId = "ca-app-pub-3940256099942544/6300978111";
        private const string TestStartupInterstitialVideoAdUnitId = "ca-app-pub-3940256099942544/8691691433";

        // TODO: 정식 출시 전 AdMob 콘솔에서 발급받은 실제 광고 단위 ID 입력
        private const string ProdBannerAdUnitId = "ca-app-pub-XXXXXXXXXXXXXXXX/BBBBBBBBBB";
        private const string ProdStartupInterstitialVideoAdUnitId = "ca-app-pub-XXXXXXXXXXXXXXXX/IIIIIIIIII";

        public static string BannerAdUnitId =>
            UseTestAds ? TestBannerAdUnitId : ProdBannerAdUnitId;

        public static string StartupInterstitialAdUnitId =>
            UseTestAds ? TestStartupInterstitialVideoAdUnitId : ProdStartupInterstitialVideoAdUnitId;

        /// <summary>
        /// 현재 사용자에게 광고를 표시해야 하는지 여부.
        /// 상시 카메라 전용 자동 시작 기기는 무인 운영을 방해하지 않도록 시작 전면 광고에서 제외한다.
        /// </summary>
        public static bool ShouldShowAds =>
            UseTestAds ? ShowAdsInTestMode : !User.IsPremium;
    }
}
