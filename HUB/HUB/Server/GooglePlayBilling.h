#pragma once

#include <cstdint>
#include <string>

// =====================================================================
// Google Play Developer API v3 (Subscriptions v2) 정식 결제 검증 + RTDN 웹훅
//
// 환경 변수 설정:
//   GOOGLE_PLAY_SERVICE_ACCOUNT_JSON : GCP 서비스 계정 JSON 키 파일 경로(또는 JSON 문자열)
//   GOOGLE_PLAY_PACKAGE_NAME         : 앱 패키지명 (기본값: com.blessnhs.cca)
//   GOOGLE_PLAY_RTDN_LISTEN_URL      : Pub/Sub Push 웹훅 수신 주소 (예: http://localhost:8085/rtdn/)
//                                      미설정 시 RTDN 리스너는 비활성(수동 검증만 사용)
//   GOOGLE_PLAY_RTDN_TOKEN           : (선택) 웹훅 ?token= 검증용 공유 비밀키
// =====================================================================
namespace GooglePlayBilling
{
	struct VerificationResult
	{
		bool apiSucceeded = false;      // Google Play API 호출 성공 여부
		bool entitled = false;          // 현재 프리미엄 권한 유효 여부 (활성/유예/취소유예 && 만료 전)
		bool goneOrExpired = false;     // HTTP 404/410 등으로 만료·무효 판정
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

	// 서비스 계정 JSON이 설정되어 있는지 여부
	bool IsConfigured();

	// 허용된 Android 패키지명 (기본 com.blessnhs.cca)
	std::string ExpectedPackageName();

	// Google Play Subscriptions v2 API로 구매 토큰 검증 (+ 미승인 활성 구독 자동 Acknowledge)
	VerificationResult VerifySubscription(
		const std::string& packageName,
		const std::string& purchaseToken,
		const std::string& expectedProductId);

	// 로그인/재접속 시 만료 경과 또는 미갱신 구독이 있으면 백그라운드로 Google API 재검증
	void RefreshUserSubscriptionsIfNeeded(int64_t dbIndex, int dbQueueType);

	// RTDN (Google Cloud Pub/Sub Push) HTTP 웹훅 리스너 시작/종료
	void StartRtdnListener();
	void StopRtdnListener();
}
