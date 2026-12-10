#pragma once

#include <cstdint>
#include <string>

// =====================================================================
// Google Play Developer API v3 (Subscriptions v2) Purchase Verifier + RTDN Webhook
//
// Env vars:
//   GOOGLE_PLAY_SERVICE_ACCOUNT_JSON : GCP Service Account JSON path (or inline JSON)
//   GOOGLE_PLAY_PACKAGE_NAME         : Expected Android package name (default: com.blessnhs.cca)
//   GOOGLE_PLAY_RTDN_LISTEN_URL      : Pub/Sub Push webhook URL (e.g. http://localhost:8085/rtdn/)
//   GOOGLE_PLAY_RTDN_TOKEN           : Optional shared secret for ?token=... verification
// =====================================================================
namespace GooglePlayBilling
{
	struct VerificationResult
	{
		bool apiSucceeded = false;
		bool entitled = false;
		bool goneOrExpired = false;
		std::string packageName;
		std::string productId;
		std::string purchaseToken;
		std::string orderId;
		std::string subscriptionState;
		int64_t expiryTimeMs = 0;
		bool autoRenewing = false;
		bool acknowledged = false;
		std::string errorDetail;
	};

	bool IsConfigured();
	std::string ExpectedPackageName();

	VerificationResult VerifySubscription(
		const std::string& packageName,
		const std::string& purchaseToken,
		const std::string& expectedProductId);

	void RefreshUserSubscriptionsIfNeeded(int64_t dbIndex, int dbQueueType);

	void StartRtdnListener();
	void StopRtdnListener();

	// Acquires a cached OAuth2 access token for FCM HTTP v1 using RS256 service account JWT.
	// Env vars: FCM_SERVICE_ACCOUNT_JSON (fallback: GOOGLE_PLAY_SERVICE_ACCOUNT_JSON, GOOGLE_APPLICATION_CREDENTIALS),
	// optional override: FCM_PROJECT_ID.
	bool AcquireFcmAccessToken(std::string& outProjectId, std::string& outAccessToken, std::string& outErr);
}
