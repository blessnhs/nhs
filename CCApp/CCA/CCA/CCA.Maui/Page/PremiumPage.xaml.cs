using CCA.Navigation;
using DependencyHelper;

namespace CCA.Page;

public partial class PremiumPage : PopupPage
{
    private string storePriceDisplay;
    private bool busy;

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
        _ = LoadStorePriceAsync();
    }

    protected override void OnDisappearing()
    {
        User.PlanChanged -= OnPlanChanged;
        base.OnDisappearing();
    }

    private async Task LoadStorePriceAsync()
    {
#if ANDROID
        string price = await CCA.Droid.PlayBillingService.QueryFormattedPriceAsync(SubscriptionPlan.PremiumProductId);
        if (!string.IsNullOrWhiteSpace(price))
        {
            storePriceDisplay = $"{price}/월";
            MainThread.BeginInvokeOnMainThread(RefreshPlanUi);
        }
#endif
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
            string priceText = storePriceDisplay ?? SubscriptionPlan.PremiumPriceDisplay;
            SubscribeButton.Text = $"프리미엄 구독하기 · {priceText}";
            SubscribeButton.IsEnabled = !busy;
        }
        RestoreButton.IsEnabled = !busy;
    }

    private async void OnSubscribeClicked(object sender, EventArgs e)
    {
        if (User.IsPremium || busy)
            return;

        busy = true;
        RefreshPlanUi();
        try
        {
#if ANDROID
            var result = await CCA.Droid.PlayBillingService.LaunchSubscriptionPurchaseAsync(
                CCA.Droid.MainActivity.activity,
                SubscriptionPlan.PremiumProductId);
            if (!result.Ok && !string.IsNullOrWhiteSpace(result.Message))
                await DisplayAlertAsync("구독 결제", result.Message, "확인");
            else if (result.Ok && !string.IsNullOrWhiteSpace(result.Message))
                DependencyService.Get<MethodExt>()?.ShowToast(result.Message);
#else
            await DisplayAlertAsync("구독 결제", "Android 기기에서 Google Play 결제를 진행할 수 있습니다.", "확인");
#endif
        }
        finally
        {
            busy = false;
            RefreshPlanUi();
        }
    }

    private async void OnRestoreClicked(object sender, EventArgs e)
    {
        if (busy)
            return;

        busy = true;
        RefreshPlanUi();
        try
        {
#if ANDROID
            var result = await CCA.Droid.PlayBillingService.RestorePurchasesAsync(silent: false);
            if (!string.IsNullOrWhiteSpace(result.Message))
                DependencyService.Get<MethodExt>()?.ShowToast(result.Message);
#endif
        }
        finally
        {
            busy = false;
            RefreshPlanUi();
        }
    }

    private async void OnCloseClicked(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
