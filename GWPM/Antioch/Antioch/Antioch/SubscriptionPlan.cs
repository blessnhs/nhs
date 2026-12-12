using System;

namespace Antioch
{
    /// <summary>
    /// 무료 / 프리미엄 구독 플랜 정책 상수.
    /// Google Play Console에 실제 구독 상품을 등록한 뒤 PremiumProductId 를 교체하면 됩니다.
    /// </summary>
    public static class SubscriptionPlan
    {
        public const bool ForceUnlockPremiumForTest = true; // 테스트용 프리미엄 전체 해제 (출시 시 false 로 전환)
        public const string PremiumProductId = "cca_premium_monthly";
        public const string PremiumPriceDisplay = "월 4,900원";

        public const int FreeMaxCameras = 1;
        public const int PremiumMaxCameras = 5;

        public const int FreeMaxStreamMinutes = 30;
        public const int PremiumMaxStreamMinutes = 0; // 0 = 무제한

        public const int FreeMaxWidth = 640;
        public const int FreeMaxHeight = 480;

        public const int PremiumMaxWidth = 1280;
        public const int PremiumMaxHeight = 720;

        public static string FormatTierName(bool isPremium) =>
            isPremium ? "프리미엄 (Premium)" : "무료 (Free)";

        public static string FormatQualityName(bool isPremium) =>
            isPremium ? $"HD ({PremiumMaxWidth}×{PremiumMaxHeight})" : $"SD ({FreeMaxWidth}×{FreeMaxHeight})";

        public static string FormatStreamLimit(bool isPremium, int maxStreamMinutes) =>
            isPremium || maxStreamMinutes <= 0 ? "무제한" : $"1회 최대 {maxStreamMinutes}분";
    }
}
