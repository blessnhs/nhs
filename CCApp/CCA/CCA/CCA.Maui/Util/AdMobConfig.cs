namespace CCA
{
    /// <summary>
    /// Google AdMob 배너 광고 단위 ID 및 표시 정책 설정.
    /// 정식 출시 시 Google AdMob 콘솔에서 발급받은 앱 ID(AndroidManifest.xml)와
    /// 아래 ProdBannerAdUnitId 를 입력한 뒤 UseTestAds = false 로 전환하세요.
    /// </summary>
    public static class AdMobConfig
    {
        // true: Google 공식 테스트 광고 ID 사용 (개발/실기기 테스트 중 정책 위반 방지)
        // false: 아래 실서비스 광고 단위 ID 사용
        public const bool UseTestAds = true;

        // 테스트 모드(UseTestAds = true)에서는 SubscriptionPlan.ForceUnlockPremiumForTest 가 켜져 있어도
        // 하단 배너 표시 여부를 확인할 수 있도록 강제로 노출한다.
        public const bool ShowAdsInTestMode = true;

        // Google 공식 Android 테스트 배너 광고 단위 ID
        private const string TestBannerAdUnitId = "ca-app-pub-3940256099942544/6300978111";
        private const string TestRewardedAdUnitId = "ca-app-pub-3940256099942544/5224354917";

        // TODO: 정식 출시 전 AdMob 콘솔에서 발급받은 실제 배너 광고 단위 ID 입력
        private const string ProdBannerAdUnitId = "ca-app-pub-XXXXXXXXXXXXXXXX/BBBBBBBBBB";

        public static string BannerAdUnitId =>
            UseTestAds ? TestBannerAdUnitId : ProdBannerAdUnitId;

        public static string RewardedAdUnitId => TestRewardedAdUnitId;

        /// <summary>
        /// 현재 사용자에게 하단 배너 광고를 표시해야 하는지 여부.
        /// </summary>
        public static bool ShouldShowAds =>
            UseTestAds ? ShowAdsInTestMode : !User.IsPremium;
    }
}
