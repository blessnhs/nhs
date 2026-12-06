using CCA.Navigation;
using DependencyHelper;

namespace CCA.Page;

public partial class PremiumPage : PopupPage
{
    public PremiumPage()
    {
        InitializeComponent();
        RefreshPlanUi();
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        User.PlanChanged += OnPlanChanged;
        RefreshPlanUi();
    }

    protected override void OnDisappearing()
    {
        User.PlanChanged -= OnPlanChanged;
        base.OnDisappearing();
    }

    private void OnPlanChanged()
    {
        MainThread.BeginInvokeOnMainThread(RefreshPlanUi);
    }

    private void RefreshPlanUi()
    {
        bool premium = User.IsPremium;
        CurrentPlanLabel.Text = $"현재 플랜 · {SubscriptionPlan.FormatTierName(premium)}";
        CurrentPlanDetailLabel.Text =
            $"카메라 최대 {User.MaxCameras}대 · 송출 {SubscriptionPlan.FormatStreamLimit(premium, User.MaxStreamMinutes)} · {SubscriptionPlan.FormatQualityName(premium)}";
        ProductIdLabel.Text = $"구독 상품 ID: {SubscriptionPlan.PremiumProductId}";

        if (premium)
        {
            SubscribeButton.Text = "프리미엄 이용 중";
            SubscribeButton.IsEnabled = false;
        }
        else
        {
            SubscribeButton.Text = $"프리미엄 구독하기 · {SubscriptionPlan.PremiumPriceDisplay}";
            SubscribeButton.IsEnabled = true;
        }
    }

    private async void OnSubscribeClicked(object sender, EventArgs e)
    {
        if (User.IsPremium)
            return;

        await DisplayAlertAsync(
            "프리미엄 구독 준비 중",
            $"Google Play Console에 구독 상품({SubscriptionPlan.PremiumProductId})을 등록하고 결제 SDK를 연동하면 이 버튼에서 바로 구독 결제가 진행됩니다.",
            "확인");
    }

    private async void OnCloseClicked(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
