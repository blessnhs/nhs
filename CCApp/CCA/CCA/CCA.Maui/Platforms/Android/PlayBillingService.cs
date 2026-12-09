using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using Android.App;
using Android.BillingClient.Api;
using AndroidApp = Android.App.Application;

namespace CCA.Droid
{
    public sealed class BillingActionResult
    {
        public bool Ok { get; init; }
        public string Message { get; init; } = "";
    }

    // =====================================================================
    // Google Play Billing Library v7 연동 (구독 결제 / 복원 / HUB 영수증 검증 전송)
    // =====================================================================
    public static class PlayBillingService
    {
        private static readonly object InitLock = new();
        private static readonly SemaphoreSlim ConnectLock = new(1, 1);
        private static BillingClient client;
        private static int loginRestoreTriggered;

        private static BillingClient GetOrCreateClient()
        {
            lock (InitLock)
            {
                if (client != null)
                    return client;

                var pendingParams = PendingPurchasesParams.NewBuilder()
                    .EnableOneTimeProducts()
                    .EnablePrepaidPlans()
                    .Build();

                client = BillingClient.NewBuilder(AndroidApp.Context)
                    .SetListener(new PurchasesListener())
                    .EnablePendingPurchases(pendingParams)
                    .Build();
                return client;
            }
        }

        private static async Task<bool> EnsureConnectedAsync()
        {
            var c = GetOrCreateClient();
            if (c.IsReady)
                return true;

            await ConnectLock.WaitAsync().ConfigureAwait(false);
            try
            {
                if (c.IsReady)
                    return true;

                var tcs = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
                c.StartConnection(new ConnectionListener(tcs));
                var completed = await Task.WhenAny(tcs.Task, Task.Delay(5000)).ConfigureAwait(false);
                return completed == tcs.Task && await tcs.Task.ConfigureAwait(false);
            }
            catch (Exception ex)
            {
                ErrorReporter.Report("Billing", ex, "EnsureConnectedAsync");
                return false;
            }
            finally
            {
                ConnectLock.Release();
            }
        }

        private static async Task<ProductDetails> QuerySubscriptionDetailsAsync(string productId)
        {
            if (!await EnsureConnectedAsync().ConfigureAwait(false))
                return null;

            var c = GetOrCreateClient();
            var product = QueryProductDetailsParams.Product.NewBuilder()
                .SetProductId(productId)
                .SetProductType(BillingClient.ProductType.Subs)
                .Build();

            var queryParams = QueryProductDetailsParams.NewBuilder()
                .SetProductList(new List<QueryProductDetailsParams.Product> { product })
                .Build();

            var queryTask = c.QueryProductDetailsAsync(queryParams);
            var completed = await Task.WhenAny(queryTask, Task.Delay(6000)).ConfigureAwait(false);
            if (completed != queryTask)
                return null;

            var result = await queryTask.ConfigureAwait(false);
            if (result?.Result?.ResponseCode == BillingResponseCode.Ok &&
                result.ProductDetails != null &&
                result.ProductDetails.Count > 0)
            {
                return result.ProductDetails[0];
            }
            return null;
        }

        public static async Task<string> QueryFormattedPriceAsync(string productId)
        {
            try
            {
                var details = await QuerySubscriptionDetailsAsync(productId).ConfigureAwait(false);
                var offer = details?.GetSubscriptionOfferDetails()?.FirstOrDefault();
                var phase = offer?.PricingPhases?.PricingPhaseList?.FirstOrDefault();
                return phase?.FormattedPrice;
            }
            catch
            {
                return null;
            }
        }

        public static async Task<BillingActionResult> LaunchSubscriptionPurchaseAsync(Activity activity, string productId)
        {
            if (activity == null || activity.IsFinishing || activity.IsDestroyed)
                return new BillingActionResult { Ok = false, Message = "결제 화면을 열 수 없습니다." };

            try
            {
                if (!await EnsureConnectedAsync().ConfigureAwait(false))
                    return new BillingActionResult { Ok = false, Message = "Google Play 결제 서비스에 연결할 수 없습니다." };

                var details = await QuerySubscriptionDetailsAsync(productId).ConfigureAwait(false);
                var offer = details?.GetSubscriptionOfferDetails()?.FirstOrDefault();
                if (details == null || offer == null || string.IsNullOrEmpty(offer.OfferToken))
                {
                    return new BillingActionResult
                    {
                        Ok = false,
                        Message = $"Google Play에서 구독 상품({productId})을 찾을 수 없습니다. Play Console 상품 등록 및 테스트 트랙 배포 후 이용할 수 있습니다."
                    };
                }

                var productParams = BillingFlowParams.ProductDetailsParams.NewBuilder()
                    .SetProductDetails(details)
                    .SetOfferToken(offer.OfferToken)
                    .Build();

                var flowBuilder = BillingFlowParams.NewBuilder()
                    .SetProductDetailsParamsList(new List<BillingFlowParams.ProductDetailsParams> { productParams });

                if (User.DBId >= 0)
                    flowBuilder.SetObfuscatedAccountId($"cca_{User.DBId}");

                var flowParams = flowBuilder.Build();
                var launchTcs = new TaskCompletionSource<BillingResult>(TaskCreationOptions.RunContinuationsAsynchronously);
                activity.RunOnUiThread(() =>
                {
                    try
                    {
                        var result = GetOrCreateClient().LaunchBillingFlow(activity, flowParams);
                        launchTcs.TrySetResult(result);
                    }
                    catch (Exception ex)
                    {
                        launchTcs.TrySetException(ex);
                    }
                });

                var billingResult = await launchTcs.Task.ConfigureAwait(false);
                if (billingResult.ResponseCode == BillingResponseCode.Ok)
                    return new BillingActionResult { Ok = true, Message = "" };

                if (billingResult.ResponseCode == BillingResponseCode.ItemAlreadyOwned)
                {
                    _ = RestorePurchasesAsync(silent: false);
                    return new BillingActionResult { Ok = true, Message = "이미 구독 중인 상품입니다. 구독 상태를 복원합니다." };
                }

                if (billingResult.ResponseCode == BillingResponseCode.UserCancelled)
                    return new BillingActionResult { Ok = false, Message = "결제가 취소되었습니다." };

                string msg = $"결제 시작 실패 ({billingResult.ResponseCode}): {billingResult.DebugMessage}";
                ErrorReporter.Report("Billing", msg);
                return new BillingActionResult { Ok = false, Message = msg };
            }
            catch (Exception ex)
            {
                ErrorReporter.Report("Billing", ex, "LaunchSubscriptionPurchaseAsync");
                return new BillingActionResult { Ok = false, Message = $"결제 처리 중 오류: {ex.Message}" };
            }
        }

        public static void RestorePurchasesOnLogin()
        {
            if (Interlocked.Exchange(ref loginRestoreTriggered, 1) != 0)
                return;
            _ = RestorePurchasesAsync(silent: true);
        }

        public static async Task<BillingActionResult> RestorePurchasesAsync(bool silent)
        {
            try
            {
                if (!await EnsureConnectedAsync().ConfigureAwait(false))
                    return new BillingActionResult { Ok = false, Message = "Google Play 결제 서비스에 연결할 수 없습니다." };

                var c = GetOrCreateClient();
                var queryParams = QueryPurchasesParams.NewBuilder()
                    .SetProductType(BillingClient.ProductType.Subs)
                    .Build();

                var queryTask = c.QueryPurchasesAsync(queryParams);
                var completed = await Task.WhenAny(queryTask, Task.Delay(6000)).ConfigureAwait(false);
                if (completed != queryTask)
                    return new BillingActionResult { Ok = false, Message = "구독 조회 시간이 초과되었습니다." };

                var purchasesResult = await queryTask.ConfigureAwait(false);
                var result = purchasesResult?.Result;
                var purchases = purchasesResult?.Purchases;
                if (result == null || result.ResponseCode != BillingResponseCode.Ok)
                {
                    string err = $"구독 조회 실패 ({result?.ResponseCode}): {result?.DebugMessage}";
                    if (!silent)
                        ErrorReporter.Report("Billing", err);
                    return new BillingActionResult { Ok = false, Message = err };
                }

                int sent = ForwardPurchasesToHub(purchases);
                if (sent > 0)
                    return new BillingActionResult { Ok = true, Message = "구독 내역을 서버에서 검증 중입니다..." };

                return new BillingActionResult { Ok = false, Message = "활성화된 Google Play 구독 내역이 없습니다." };
            }
            catch (Exception ex)
            {
                if (!silent)
                    ErrorReporter.Report("Billing", ex, "RestorePurchasesAsync");
                return new BillingActionResult { Ok = false, Message = $"구독 복원 오류: {ex.Message}" };
            }
        }

        private static int ForwardPurchasesToHub(IList<Purchase> purchases)
        {
            if (purchases == null || purchases.Count == 0)
                return 0;

            string packageName = AndroidApp.Context?.PackageName ?? "com.blessnhs.cca";
            int sent = 0;
            foreach (var purchase in purchases)
            {
                if (purchase == null || purchase.PurchaseState != PurchaseState.Purchased)
                    continue;
                if (string.IsNullOrEmpty(purchase.PurchaseToken))
                    continue;

                string productId = purchase.Products?.FirstOrDefault(p => p == SubscriptionPlan.PremiumProductId)
                    ?? purchase.Products?.FirstOrDefault();
                if (string.IsNullOrEmpty(productId))
                    continue;

                if (NetProcess.SendVerifyPurchase(packageName, productId, purchase.PurchaseToken))
                    sent++;
            }
            return sent;
        }

        private sealed class ConnectionListener(TaskCompletionSource<bool> tcs)
            : Java.Lang.Object, IBillingClientStateListener
        {
            public void OnBillingSetupFinished(BillingResult billingResult)
            {
                tcs.TrySetResult(billingResult.ResponseCode == BillingResponseCode.Ok);
            }

            public void OnBillingServiceDisconnected()
            {
                tcs.TrySetResult(false);
            }
        }

        private sealed class PurchasesListener : Java.Lang.Object, IPurchasesUpdatedListener
        {
            public void OnPurchasesUpdated(BillingResult billingResult, IList<Purchase> purchases)
            {
                if (billingResult.ResponseCode == BillingResponseCode.Ok && purchases != null)
                {
                    int sent = ForwardPurchasesToHub(purchases);
                    if (sent > 0)
                        DependencyService.Get<DependencyHelper.MethodExt>()?.ShowToast("결제 영수증을 서버에서 검증 중입니다...");
                }
                else if (billingResult.ResponseCode == BillingResponseCode.UserCancelled)
                {
                    DependencyService.Get<DependencyHelper.MethodExt>()?.ShowToast("결제가 취소되었습니다.");
                }
                else if (billingResult.ResponseCode == BillingResponseCode.ItemAlreadyOwned)
                {
                    _ = RestorePurchasesAsync(silent: false);
                }
                else
                {
                    string msg = $"Google Play 결제 오류 ({billingResult.ResponseCode}): {billingResult.DebugMessage}";
                    ErrorReporter.Report("Billing", msg);
                    DependencyService.Get<DependencyHelper.MethodExt>()?.ShowToast("결제 처리에 실패했습니다.");
                }
            }
        }
    }
}
