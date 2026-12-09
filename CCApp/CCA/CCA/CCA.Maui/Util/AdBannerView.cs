using Microsoft.Maui.Controls;

namespace CCA
{
    /// <summary>
    /// 메인 화면 하단에 표시되는 네이티브 AdMob 배너 광고 호스트 뷰.
    /// Android 구현은 Platforms/Android/AdBannerViewHandler.cs 에 정의되어 있다.
    /// </summary>
    public class AdBannerView : View
    {
        public static readonly BindableProperty AdUnitIdProperty =
            BindableProperty.Create(nameof(AdUnitId), typeof(string), typeof(AdBannerView), defaultValue: AdMobConfig.BannerAdUnitId);

        public string AdUnitId
        {
            get => (string)GetValue(AdUnitIdProperty);
            set => SetValue(AdUnitIdProperty, value);
        }
    }
}
