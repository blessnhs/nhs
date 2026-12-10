#include "StdAfx.h"
#include "GooglePlayBilling.h"
#include "PacketRegistry.h"

#include <wincrypt.h>
#include <bcrypt.h>
#include <cpprest/http_listener.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace
{
	constexpr const char* kDefaultPackageName = "com.blessnhs.cca";
	constexpr const char* kDefaultTokenUri = "https://oauth2.googleapis.com/token";
	constexpr const char* kAndroidPublisherScope = "https://www.googleapis.com/auth/androidpublisher";
	constexpr const char* kFirebaseMessagingScope = "https://www.googleapis.com/auth/firebase.messaging";

	struct ServiceAccountConfig
	{
		bool loaded = false;
		bool valid = false;
		std::string projectId;
		std::string clientEmail;
		std::string privateKeyPem;
		std::string tokenUri = kDefaultTokenUri;
	};

	struct CachedAccessToken
	{
		std::string token;
		int64_t expirySec = 0;
	};

	std::mutex g_authMutex;
	ServiceAccountConfig g_saConfig;
	CachedAccessToken g_cachedToken;
	bool g_warnedNotConfigured = false;

	std::mutex g_fcmAuthMutex;
	ServiceAccountConfig g_fcmSaConfig;
	CachedAccessToken g_fcmCachedToken;
	bool g_warnedFcmNotConfigured = false;

	std::mutex g_rtdnMutex;
	std::unique_ptr<web::http::experimental::listener::http_listener> g_rtdnListener;

	int64_t NowEpochSec()
	{
		return std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
	}

	int64_t NowEpochMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
	}

	std::string ReadEnv(const char* name)
	{
		char* buf = nullptr;
		size_t len = 0;
		if (_dupenv_s(&buf, &len, name) != 0 || buf == nullptr)
			return {};
		std::string val(buf);
		free(buf);
		while (!val.empty() && (val.back() == '\r' || val.back() == '\n' || val.back() == ' '))
			val.pop_back();
		return val;
	}

	std::string Base64UrlEncode(const BYTE* data, size_t len)
	{
		static const char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
		std::string out;
		out.reserve(((len + 2) / 3) * 4);
		size_t i = 0;
		while (i + 3 <= len)
		{
			uint32_t n = (static_cast<uint32_t>(data[i]) << 16) |
				(static_cast<uint32_t>(data[i + 1]) << 8) |
				static_cast<uint32_t>(data[i + 2]);
			out.push_back(kTable[(n >> 18) & 63]);
			out.push_back(kTable[(n >> 12) & 63]);
			out.push_back(kTable[(n >> 6) & 63]);
			out.push_back(kTable[n & 63]);
			i += 3;
		}
		if (i < len)
		{
			uint32_t n = static_cast<uint32_t>(data[i]) << 16;
			if (i + 1 < len)
				n |= static_cast<uint32_t>(data[i + 1]) << 8;
			out.push_back(kTable[(n >> 18) & 63]);
			out.push_back(kTable[(n >> 12) & 63]);
			if (i + 1 < len)
				out.push_back(kTable[(n >> 6) & 63]);
		}
		return out;
	}

	std::string Base64UrlEncode(const std::string& s)
	{
		return Base64UrlEncode(reinterpret_cast<const BYTE*>(s.data()), s.size());
	}

	bool Base64Decode(const std::string& b64, std::vector<BYTE>& out)
	{
		DWORD outLen = 0;
		if (!CryptStringToBinaryA(b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, nullptr, &outLen, nullptr, nullptr))
			return false;
		out.resize(outLen);
		if (!CryptStringToBinaryA(b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, out.data(), &outLen, nullptr, nullptr))
		{
			out.clear();
			return false;
		}
		out.resize(outLen);
		return true;
	}

	// PEM ("-----BEGIN PRIVATE KEY----- ... -----END PRIVATE KEY-----") -> DER bytes
	bool ExtractPemBody(const std::string& pem, std::vector<BYTE>& der)
	{
		std::string b64;
		b64.reserve(pem.size());
		std::istringstream iss(pem);
		std::string line;
		while (std::getline(iss, line))
		{
			if (line.find("-----BEGIN") != std::string::npos || line.find("-----END") != std::string::npos)
				continue;
			for (char c : line)
			{
				if (c != '\r' && c != '\n' && c != ' ' && c != '\t')
					b64.push_back(c);
			}
		}
		if (b64.empty())
			return false;
		return Base64Decode(b64, der);
	}

	// Windows CNG (RS256 = RSA PKCS#1 v1.5 + SHA-256)
	bool SignRs256(const std::string& signingInput, const std::string& privateKeyPem, std::vector<BYTE>& outSignature)
	{
		std::vector<BYTE> pkcs8Der;
		if (!ExtractPemBody(privateKeyPem, pkcs8Der))
			return false;

		CRYPT_PRIVATE_KEY_INFO* pkcs8Info = nullptr;
		DWORD pkcs8InfoSize = 0;
		if (!CryptDecodeObjectEx(
			X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
			PKCS_PRIVATE_KEY_INFO,
			pkcs8Der.data(),
			static_cast<DWORD>(pkcs8Der.size()),
			CRYPT_DECODE_ALLOC_FLAG,
			nullptr,
			&pkcs8Info,
			&pkcs8InfoSize))
		{
			return false;
		}

		BYTE* rsaKeyBlob = nullptr;
		DWORD rsaKeyBlobSize = 0;
		const BOOL decodedRsa = CryptDecodeObjectEx(
			X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
			CNG_RSA_PRIVATE_KEY_BLOB,
			pkcs8Info->PrivateKey.pbData,
			pkcs8Info->PrivateKey.cbData,
			CRYPT_DECODE_ALLOC_FLAG,
			nullptr,
			&rsaKeyBlob,
			&rsaKeyBlobSize);
		LocalFree(pkcs8Info);
		if (!decodedRsa || rsaKeyBlob == nullptr)
			return false;

		BCRYPT_ALG_HANDLE hSha256 = nullptr;
		BCRYPT_HASH_HANDLE hHash = nullptr;
		BCRYPT_ALG_HANDLE hRsa = nullptr;
		BCRYPT_KEY_HANDLE hKey = nullptr;
		bool ok = false;

		do
		{
			if (BCryptOpenAlgorithmProvider(&hSha256, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0)
				break;

			DWORD hashObjLen = 0, cbData = 0, hashLen = 0;
			if (BCryptGetProperty(hSha256, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjLen), sizeof(hashObjLen), &cbData, 0) != 0)
				break;
			if (BCryptGetProperty(hSha256, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0) != 0)
				break;

			std::vector<BYTE> hashObj(hashObjLen);
			std::vector<BYTE> digest(hashLen);
			if (BCryptCreateHash(hSha256, &hHash, hashObj.data(), hashObjLen, nullptr, 0, 0) != 0)
				break;
			if (BCryptHashData(hHash, reinterpret_cast<PUCHAR>(const_cast<char*>(signingInput.data())), static_cast<ULONG>(signingInput.size()), 0) != 0)
				break;
			if (BCryptFinishHash(hHash, digest.data(), hashLen, 0) != 0)
				break;

			if (BCryptOpenAlgorithmProvider(&hRsa, BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0)
				break;
			if (BCryptImportKeyPair(hRsa, nullptr, BCRYPT_RSAPRIVATE_BLOB, &hKey, rsaKeyBlob, rsaKeyBlobSize, 0) != 0)
				break;

			BCRYPT_PKCS1_PADDING_INFO padInfo{};
			padInfo.pszAlgId = BCRYPT_SHA256_ALGORITHM;
			DWORD sigLen = 0;
			if (BCryptSignHash(hKey, &padInfo, digest.data(), hashLen, nullptr, 0, &sigLen, BCRYPT_PAD_PKCS1) != 0)
				break;

			outSignature.resize(sigLen);
			if (BCryptSignHash(hKey, &padInfo, digest.data(), hashLen, outSignature.data(), sigLen, &sigLen, BCRYPT_PAD_PKCS1) != 0)
			{
				outSignature.clear();
				break;
			}
			outSignature.resize(sigLen);
			ok = true;
		} while (false);

		if (hKey) BCryptDestroyKey(hKey);
		if (hRsa) BCryptCloseAlgorithmProvider(hRsa, 0);
		if (hHash) BCryptDestroyHash(hHash);
		if (hSha256) BCryptCloseAlgorithmProvider(hSha256, 0);
		LocalFree(rsaKeyBlob);
		return ok;
	}

	bool ParseServiceAccountSource(const std::string& source, const char* logPrefix, ServiceAccountConfig& cfg)
	{
		if (source.empty())
			return false;

		std::string jsonText;
		if (source.front() == '{')
		{
			jsonText = source;
		}
		else
		{
			std::ifstream ifs(source, std::ios::binary);
			if (!ifs.is_open())
			{
				SYSLOG().Write("%s Failed to open service account JSON file: %s\n", logPrefix, source.c_str());
				return false;
			}
			std::ostringstream oss;
			oss << ifs.rdbuf();
			jsonText = oss.str();
		}

		try
		{
			auto doc = web::json::value::parse(utility::conversions::to_string_t(jsonText));
			if (doc.has_field(U("project_id")) && doc[U("project_id")].is_string())
				cfg.projectId = utility::conversions::to_utf8string(doc[U("project_id")].as_string());
			if (doc.has_field(U("client_email")) && doc[U("client_email")].is_string())
				cfg.clientEmail = utility::conversions::to_utf8string(doc[U("client_email")].as_string());
			if (doc.has_field(U("private_key")) && doc[U("private_key")].is_string())
				cfg.privateKeyPem = utility::conversions::to_utf8string(doc[U("private_key")].as_string());
			if (doc.has_field(U("token_uri")) && doc[U("token_uri")].is_string())
				cfg.tokenUri = utility::conversions::to_utf8string(doc[U("token_uri")].as_string());

			cfg.valid = !cfg.clientEmail.empty() && !cfg.privateKeyPem.empty();
			if (!cfg.valid)
				SYSLOG().Write("%s Service account JSON missing client_email or private_key\n", logPrefix);
			else
				SYSLOG().Write("%s Loaded service account: %s (project=%s)\n", logPrefix, cfg.clientEmail.c_str(), cfg.projectId.c_str());
		}
		catch (const std::exception& ex)
		{
			SYSLOG().Write("%s Invalid service account JSON: %s\n", logPrefix, ex.what());
			cfg.valid = false;
		}
		return cfg.valid;
	}

	bool LoadServiceAccountLocked()
	{
		if (g_saConfig.loaded)
			return g_saConfig.valid;
		g_saConfig.loaded = true;
		return ParseServiceAccountSource(ReadEnv("GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"), "[HUB/billing]", g_saConfig);
	}

	bool LoadFcmServiceAccountLocked()
	{
		if (g_fcmSaConfig.loaded)
			return g_fcmSaConfig.valid;
		g_fcmSaConfig.loaded = true;

		std::string source = ReadEnv("FCM_SERVICE_ACCOUNT_JSON");
		if (source.empty())
			source = ReadEnv("GOOGLE_PLAY_SERVICE_ACCOUNT_JSON");
		if (source.empty())
			source = ReadEnv("GOOGLE_APPLICATION_CREDENTIALS");
		return ParseServiceAccountSource(source, "[HUB/fcm]", g_fcmSaConfig);
	}

	std::string ExchangeJwtForAccessToken(
		const std::string& clientEmail,
		const std::string& privateKeyPem,
		const std::string& tokenUri,
		const char* scope,
		const char* logPrefix,
		int64_t& outExpirySec,
		std::string& outErr)
	{
		const int64_t iat = NowEpochSec();
		const int64_t exp = iat + 3600;

		web::json::value header = web::json::value::object();
		header[U("alg")] = web::json::value::string(U("RS256"));
		header[U("typ")] = web::json::value::string(U("JWT"));

		web::json::value claims = web::json::value::object();
		claims[U("iss")] = web::json::value::string(utility::conversions::to_string_t(clientEmail));
		claims[U("scope")] = web::json::value::string(utility::conversions::to_string_t(scope));
		claims[U("aud")] = web::json::value::string(utility::conversions::to_string_t(tokenUri));
		claims[U("iat")] = web::json::value::number(iat);
		claims[U("exp")] = web::json::value::number(exp);

		const std::string headerUtf8 = utility::conversions::to_utf8string(header.serialize());
		const std::string claimsUtf8 = utility::conversions::to_utf8string(claims.serialize());
		const std::string signingInput = Base64UrlEncode(headerUtf8) + "." + Base64UrlEncode(claimsUtf8);

		std::vector<BYTE> sig;
		if (!SignRs256(signingInput, privateKeyPem, sig))
		{
			outErr = "jwt_rs256_sign_failed";
			SYSLOG().Write("%s Failed to sign OAuth2 JWT with RS256\n", logPrefix);
			return {};
		}

		const std::string jwt = signingInput + "." + Base64UrlEncode(sig.data(), sig.size());

		try
		{
			web::http::client::http_client_config cfg;
			cfg.set_timeout(utility::seconds(10));
			web::http::client::http_client client(utility::conversions::to_string_t(tokenUri), cfg);

			web::http::http_request req(web::http::methods::POST);
			req.headers().set_content_type(U("application/x-www-form-urlencoded"));
			std::string body = "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Ajwt-bearer&assertion=" + jwt;
			req.set_body(body, "application/x-www-form-urlencoded");

			auto resp = client.request(req).get();
			if (resp.status_code() != web::http::status_codes::OK)
			{
				outErr = "oauth_token_http_" + std::to_string(resp.status_code());
				SYSLOG().Write("%s OAuth2 token exchange failed HTTP=%u\n", logPrefix, static_cast<unsigned>(resp.status_code()));
				return {};
			}

			auto json = resp.extract_json().get();
			if (!json.has_field(U("access_token")) || !json[U("access_token")].is_string())
			{
				outErr = "oauth_missing_access_token";
				return {};
			}

			std::string accessToken = utility::conversions::to_utf8string(json[U("access_token")].as_string());
			int64_t expiresIn = 3600;
			if (json.has_field(U("expires_in")) && json[U("expires_in")].is_number())
				expiresIn = json[U("expires_in")].as_number().to_int64();

			outExpirySec = NowEpochSec() + expiresIn;
			return accessToken;
		}
		catch (const std::exception& ex)
		{
			outErr = std::string("oauth_exception:") + ex.what();
			SYSLOG().Write("%s OAuth2 token exchange exception: %s\n", logPrefix, ex.what());
			return {};
		}
	}

	std::string AcquireAccessToken(std::string& outErr)
	{
		std::string clientEmail;
		std::string privateKeyPem;
		std::string tokenUri;
		{
			std::lock_guard<std::mutex> lock(g_authMutex);
			if (!LoadServiceAccountLocked())
			{
				if (!g_warnedNotConfigured)
				{
					g_warnedNotConfigured = true;
					SYSLOG().Write("[HUB/billing] GOOGLE_PLAY_SERVICE_ACCOUNT_JSON is not configured\n");
				}
				outErr = "service_account_not_configured";
				return {};
			}

			const int64_t nowSec = NowEpochSec();
			if (!g_cachedToken.token.empty() && nowSec + 120 < g_cachedToken.expirySec)
				return g_cachedToken.token;

			clientEmail = g_saConfig.clientEmail;
			privateKeyPem = g_saConfig.privateKeyPem;
			tokenUri = g_saConfig.tokenUri;
		}

		int64_t expirySec = 0;
		std::string accessToken = ExchangeJwtForAccessToken(
			clientEmail, privateKeyPem, tokenUri,
			kAndroidPublisherScope, "[HUB/billing]", expirySec, outErr);
		if (!accessToken.empty())
		{
			std::lock_guard<std::mutex> lock(g_authMutex);
			g_cachedToken.token = accessToken;
			g_cachedToken.expirySec = expirySec;
		}
		return accessToken;
	}

	// RFC3339 ("2026-12-31T23:59:59.123456Z") -> Unix epoch milliseconds
	int64_t ParseRfc3339ToEpochMs(const std::string& iso)
	{
		int year = 0, month = 0, day = 0, hour = 0, min = 0, sec = 0;
		if (sscanf_s(iso.c_str(), "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &min, &sec) != 6)
			return 0;

		std::tm tmVal{};
		tmVal.tm_year = year - 1900;
		tmVal.tm_mon = month - 1;
		tmVal.tm_mday = day;
		tmVal.tm_hour = hour;
		tmVal.tm_min = min;
		tmVal.tm_sec = sec;
		const time_t epochSec = _mkgmtime(&tmVal);
		if (epochSec <= 0)
			return 0;

		int64_t fracMs = 0;
		const size_t dotPos = iso.find('.');
		if (dotPos != std::string::npos)
		{
			int digits = 0;
			int scale = 100;
			for (size_t i = dotPos + 1; i < iso.size() && digits < 3; ++i)
			{
				char c = iso[i];
				if (c < '0' || c > '9')
					break;
				fracMs += (c - '0') * scale;
				scale /= 10;
				++digits;
			}
		}
		return static_cast<int64_t>(epochSec) * 1000LL + fracMs;
	}

	bool IsEntitledState(const std::string& state, int64_t expiryTimeMs, int64_t nowMs)
	{
		if (expiryTimeMs <= nowMs)
			return false;
		return state == "SUBSCRIPTION_STATE_ACTIVE" ||
			state == "SUBSCRIPTION_STATE_IN_GRACE_PERIOD" ||
			state == "SUBSCRIPTION_STATE_CANCELED";
	}

	bool AcknowledgeSubscription(const std::string& accessToken, const std::string& packageName, const std::string& productId, const std::string& purchaseToken)
	{
		if (accessToken.empty() || packageName.empty() || productId.empty() || purchaseToken.empty())
			return false;
		try
		{
			web::http::client::http_client_config cfg;
			cfg.set_timeout(utility::seconds(10));
			web::http::client::http_client client(U("https://androidpublisher.googleapis.com"), cfg);

			std::string path = "/androidpublisher/v3/applications/" + packageName +
				"/purchases/subscriptions/" + productId +
				"/tokens/" + purchaseToken + ":acknowledge";

			web::http::http_request req(web::http::methods::POST);
			req.set_request_uri(utility::conversions::to_string_t(path));
			req.headers().add(U("Authorization"), utility::conversions::to_string_t("Bearer " + accessToken));
			req.set_body(U("{}"), U("application/json"));

			auto resp = client.request(req).get();
			const auto status = resp.status_code();
			if (status == web::http::status_codes::NoContent || status == web::http::status_codes::OK)
			{
				SYSLOG().Write("[HUB/billing] Acknowledged subscription product=%s\n", productId.c_str());
				return true;
			}
			SYSLOG().Write("[HUB/billing] Acknowledge failed product=%s HTTP=%u\n", productId.c_str(), static_cast<unsigned>(status));
		}
		catch (const std::exception& ex)
		{
			SYSLOG().Write("[HUB/billing] Acknowledge exception: %s\n", ex.what());
		}
		return false;
	}

	void ApplyTokenSyncToDb(
		const std::string& packageName,
		const std::string& purchaseToken,
		const std::string& fallbackProductId,
		bool forceRevoked)
	{
		Hub::PostHttp([packageName, purchaseToken, fallbackProductId, forceRevoked]()
		{
			std::string finalState = "REVOKED";
			int64_t finalExpiryMs = 0;
			bool finalAutoRenew = false;
			bool finalAck = true;
			std::string finalOrderId;
			std::string finalProductId = fallbackProductId;

			if (!forceRevoked)
			{
				auto vr = GooglePlayBilling::VerifySubscription(packageName, purchaseToken, "");
				if (!vr.apiSucceeded && !vr.goneOrExpired)
					return;

				finalState = vr.goneOrExpired ? "SUBSCRIPTION_STATE_EXPIRED" : vr.subscriptionState;
				finalExpiryMs = vr.goneOrExpired ? 0 : vr.expiryTimeMs;
				finalAutoRenew = vr.autoRenewing;
				finalAck = vr.acknowledged;
				finalOrderId = vr.orderId;
				if (!vr.productId.empty())
					finalProductId = vr.productId;
			}

			Hub::PostDB(MSG_TYPE_DB_1, [packageName, purchaseToken, finalProductId, finalState, finalExpiryMs, finalAutoRenew, finalAck, finalOrderId](MongoDB& db)
			{
				int64_t ownerIndex = -1;
				int ret = db.UpdateSubscriptionByToken(
					purchaseToken,
					finalState,
					finalExpiryMs,
					finalAutoRenew,
					finalAck,
					finalOrderId,
					ownerIndex);
				if (ret == 0 && ownerIndex >= 0)
				{
					auto activeList = db.GetPurchaseList(ownerIndex);
					PLAYERMGR.UpdateAccountPurchases(ownerIndex, activeList, packageName, finalProductId);
					SYSLOG().Write("[HUB/rtdn] Synced subscription index=%lld state=%s expiryMs=%lld activeCount=%zu\n",
						static_cast<long long>(ownerIndex),
						finalState.c_str(),
						static_cast<long long>(finalExpiryMs),
						activeList.size());
				}
			});
		});
	}

	void HandleRtdnPost(web::http::http_request request)
	{
		try
		{
			const std::string expectedToken = ReadEnv("GOOGLE_PLAY_RTDN_TOKEN");
			if (!expectedToken.empty())
			{
				auto queryMap = web::uri::split_query(request.request_uri().query());
				auto it = queryMap.find(U("token"));
				if (it == queryMap.end() || utility::conversions::to_utf8string(it->second) != expectedToken)
				{
					request.reply(web::http::status_codes::Forbidden, U("invalid token"));
					return;
				}
			}

			auto bodyJson = request.extract_json().get();
			if (!bodyJson.has_field(U("message")) || !bodyJson[U("message")].is_object())
			{
				request.reply(web::http::status_codes::BadRequest, U("missing message"));
				return;
			}

			auto msgObj = bodyJson[U("message")];
			if (!msgObj.has_field(U("data")) || !msgObj[U("data")].is_string())
			{
				request.reply(web::http::status_codes::OK, U("no data"));
				return;
			}

			std::string dataB64 = utility::conversions::to_utf8string(msgObj[U("data")].as_string());
			std::vector<BYTE> decodedBytes;
			if (!Base64Decode(dataB64, decodedBytes))
			{
				request.reply(web::http::status_codes::BadRequest, U("invalid base64"));
				return;
			}

			std::string notifStr(reinterpret_cast<const char*>(decodedBytes.data()), decodedBytes.size());
			auto notif = web::json::value::parse(utility::conversions::to_string_t(notifStr));

			std::string pkg;
			if (notif.has_field(U("packageName")) && notif[U("packageName")].is_string())
				pkg = utility::conversions::to_utf8string(notif[U("packageName")].as_string());

			if (!pkg.empty() && pkg != GooglePlayBilling::ExpectedPackageName())
			{
				SYSLOG().Write("[HUB/rtdn] Ignored notification for foreign package=%s\n", pkg.c_str());
				request.reply(web::http::status_codes::OK, U("ignored"));
				return;
			}
			if (pkg.empty())
				pkg = GooglePlayBilling::ExpectedPackageName();

			if (notif.has_field(U("testNotification")))
			{
				SYSLOG().Write("[HUB/rtdn] Test notification received for package=%s\n", pkg.c_str());
				request.reply(web::http::status_codes::OK, U("ok"));
				return;
			}

			if (notif.has_field(U("subscriptionNotification")) && notif[U("subscriptionNotification")].is_object())
			{
				auto sub = notif[U("subscriptionNotification")];
				int notifType = 0;
				std::string purchaseToken;
				std::string subscriptionId;
				if (sub.has_field(U("notificationType")) && sub[U("notificationType")].is_number())
					notifType = sub[U("notificationType")].as_integer();
				if (sub.has_field(U("purchaseToken")) && sub[U("purchaseToken")].is_string())
					purchaseToken = utility::conversions::to_utf8string(sub[U("purchaseToken")].as_string());
				if (sub.has_field(U("subscriptionId")) && sub[U("subscriptionId")].is_string())
					subscriptionId = utility::conversions::to_utf8string(sub[U("subscriptionId")].as_string());

				SYSLOG().Write("[HUB/rtdn] Subscription notification type=%d product=%s\n", notifType, subscriptionId.c_str());
				if (!purchaseToken.empty())
				{
					// notificationType == 12 (SUBSCRIPTION_REVOKED) 는 즉시 회수
					const bool forceRevoked = (notifType == 12);
					ApplyTokenSyncToDb(pkg, purchaseToken, subscriptionId, forceRevoked);
				}
			}
			else if (notif.has_field(U("voidedPurchaseNotification")) && notif[U("voidedPurchaseNotification")].is_object())
			{
				auto voided = notif[U("voidedPurchaseNotification")];
				std::string purchaseToken;
				if (voided.has_field(U("purchaseToken")) && voided[U("purchaseToken")].is_string())
					purchaseToken = utility::conversions::to_utf8string(voided[U("purchaseToken")].as_string());

				SYSLOG().Write("[HUB/rtdn] Voided purchase (refund/chargeback) received\n");
				if (!purchaseToken.empty())
					ApplyTokenSyncToDb(pkg, purchaseToken, Player::kPremiumProductId, true);
			}

			request.reply(web::http::status_codes::OK, U("ok"));
		}
		catch (const std::exception& ex)
		{
			SYSLOG().Write("[HUB/rtdn] Webhook parse error: %s\n", ex.what());
			request.reply(web::http::status_codes::BadRequest, U("bad request"));
		}
	}
}

namespace GooglePlayBilling
{
	bool IsConfigured()
	{
		std::lock_guard<std::mutex> lock(g_authMutex);
		return LoadServiceAccountLocked();
	}

	std::string ExpectedPackageName()
	{
		std::string envPkg = ReadEnv("GOOGLE_PLAY_PACKAGE_NAME");
		return envPkg.empty() ? std::string(kDefaultPackageName) : envPkg;
	}

	VerificationResult VerifySubscription(
		const std::string& packageName,
		const std::string& purchaseToken,
		const std::string& expectedProductId)
	{
		VerificationResult res;
		res.packageName = packageName;
		res.purchaseToken = purchaseToken;

		const std::string allowedPkg = ExpectedPackageName();
		if (packageName != allowedPkg)
		{
			res.errorDetail = "package_name_mismatch";
			SYSLOG().Write("[HUB/billing] Rejected packageName=%s (expected %s)\n", packageName.c_str(), allowedPkg.c_str());
			return res;
		}
		if (purchaseToken.empty() || purchaseToken.size() > 512)
		{
			res.errorDetail = "invalid_purchase_token";
			return res;
		}

		std::string authErr;
		std::string accessToken = AcquireAccessToken(authErr);
		if (accessToken.empty())
		{
			res.errorDetail = authErr;
			return res;
		}

		try
		{
			web::http::client::http_client_config cfg;
			cfg.set_timeout(utility::seconds(10));
			web::http::client::http_client client(U("https://androidpublisher.googleapis.com"), cfg);

			std::string path = "/androidpublisher/v3/applications/" + packageName +
				"/purchases/subscriptionsv2/tokens/" + purchaseToken;

			web::http::http_request req(web::http::methods::GET);
			req.set_request_uri(utility::conversions::to_string_t(path));
			req.headers().add(U("Authorization"), utility::conversions::to_string_t("Bearer " + accessToken));

			auto resp = client.request(req).get();
			const auto status = resp.status_code();
			if (status == web::http::status_codes::NotFound || status == web::http::status_codes::Gone)
			{
				res.goneOrExpired = true;
				res.subscriptionState = "SUBSCRIPTION_STATE_EXPIRED";
				res.errorDetail = "subscription_not_found_or_expired";
				return res;
			}
			if (status != web::http::status_codes::OK)
			{
				res.errorDetail = "play_api_http_" + std::to_string(status);
				SYSLOG().Write("[HUB/billing] Subscriptions v2 GET failed HTTP=%u\n", static_cast<unsigned>(status));
				return res;
			}

			auto json = resp.extract_json().get();
			res.apiSucceeded = true;

			if (json.has_field(U("subscriptionState")) && json[U("subscriptionState")].is_string())
				res.subscriptionState = utility::conversions::to_utf8string(json[U("subscriptionState")].as_string());
			if (json.has_field(U("latestOrderId")) && json[U("latestOrderId")].is_string())
				res.orderId = utility::conversions::to_utf8string(json[U("latestOrderId")].as_string());
			if (json.has_field(U("acknowledgementState")) && json[U("acknowledgementState")].is_string())
				res.acknowledged = (utility::conversions::to_utf8string(json[U("acknowledgementState")].as_string()) == "ACKNOWLEDGEMENT_STATE_ACKNOWLEDGED");

			if (json.has_field(U("lineItems")) && json[U("lineItems")].is_array())
			{
				auto items = json[U("lineItems")].as_array();
				for (const auto& item : items)
				{
					if (!item.is_object())
						continue;
					std::string itemProductId;
					if (item.has_field(U("productId")) && item.at(U("productId")).is_string())
						itemProductId = utility::conversions::to_utf8string(item.at(U("productId")).as_string());

					if (!expectedProductId.empty() && itemProductId != expectedProductId)
						continue;

					res.productId = itemProductId;
					if (item.has_field(U("expiryTime")) && item.at(U("expiryTime")).is_string())
						res.expiryTimeMs = ParseRfc3339ToEpochMs(utility::conversions::to_utf8string(item.at(U("expiryTime")).as_string()));
					if (item.has_field(U("autoRenewingPlan")) && item.at(U("autoRenewingPlan")).is_object())
					{
						const auto& plan = item.at(U("autoRenewingPlan"));
						if (plan.has_field(U("autoRenewEnabled")) && plan.at(U("autoRenewEnabled")).is_boolean())
							res.autoRenewing = plan.at(U("autoRenewEnabled")).as_bool();
					}
					break;
				}
			}

			if (!expectedProductId.empty() && res.productId != expectedProductId)
			{
				res.errorDetail = "product_id_mismatch";
				res.entitled = false;
				return res;
			}

			res.entitled = IsEntitledState(res.subscriptionState, res.expiryTimeMs, NowEpochMs());

			// 활성 구독이 아직 Acknowledge 되지 않았으면 즉시 Acknowledge (3일 후 자동 환불 방지)
			if (res.entitled && !res.acknowledged && !res.productId.empty())
			{
				if (AcknowledgeSubscription(accessToken, packageName, res.productId, purchaseToken))
					res.acknowledged = true;
			}

			SYSLOG().Write("[HUB/billing] Verified product=%s state=%s entitled=%d expiryMs=%lld ack=%d order=%s\n",
				res.productId.c_str(),
				res.subscriptionState.c_str(),
				res.entitled ? 1 : 0,
				static_cast<long long>(res.expiryTimeMs),
				res.acknowledged ? 1 : 0,
				res.orderId.c_str());
			return res;
		}
		catch (const std::exception& ex)
		{
			res.errorDetail = std::string("play_api_exception:") + ex.what();
			SYSLOG().Write("[HUB/billing] VerifySubscription exception: %s\n", ex.what());
			return res;
		}
	}

	void RefreshUserSubscriptionsIfNeeded(int64_t dbIndex, int dbQueueType)
	{
		if (dbIndex < 0 || !IsConfigured())
			return;

		Hub::PostDB(dbQueueType, [dbIndex](MongoDB& db)
		{
			auto records = db.GetSubscriptionsForUser(dbIndex);
			const int64_t nowMs = NowEpochMs();
			for (const auto& rec : records)
			{
				if (rec.purchaseToken.empty())
					continue;
				const bool alreadyTerminal =
					rec.subscriptionState == "SUBSCRIPTION_STATE_EXPIRED" ||
					rec.subscriptionState == "REVOKED";
				// 만료 시간이 지났는데 아직 EXPIRED/REVOKED가 아니면(서버 중단 중 RTDN 누락 등) Google API로 재확인
				if (!alreadyTerminal && rec.expiryTimeMs <= nowMs)
				{
					ApplyTokenSyncToDb(
						rec.packageName.empty() ? ExpectedPackageName() : rec.packageName,
						rec.purchaseToken,
						rec.productId,
						false);
				}
			}
		});
	}

	void HandleHttpGet(web::http::http_request req)
	{
		std::string path = utility::conversions::to_utf8string(req.request_uri().path());
		std::string fileName;
		if (path.find("privacy.html") != std::string::npos)
			fileName = "privacy.html";
		else if (path.find("terms.html") != std::string::npos)
			fileName = "terms.html";
		else if (path.find("account-deletion.html") != std::string::npos)
			fileName = "account-deletion.html";

		if (!fileName.empty())
		{
			std::string docsDir = ReadEnv("CCA_DOCS_DIR");
			std::vector<std::string> candidates;
			if (!docsDir.empty())
				candidates.push_back(docsDir + "\\" + fileName);
			candidates.push_back("..\\..\\docs\\" + fileName);
			candidates.push_back("..\\docs\\" + fileName);
			candidates.push_back("docs\\" + fileName);

			for (const auto& candidate : candidates)
			{
				std::ifstream ifs(candidate, std::ios::binary);
				if (ifs.is_open())
				{
					std::ostringstream oss;
					oss << ifs.rdbuf();
					web::http::http_response resp(web::http::status_codes::OK);
					resp.headers().set_content_type(U("text/html; charset=utf-8"));
					resp.set_body(oss.str(), "text/html; charset=utf-8");
					req.reply(resp);
					return;
				}
			}
			req.reply(web::http::status_codes::NotFound, U("HTML document not found"));
			return;
		}

		req.reply(web::http::status_codes::OK, U("CCA HUB HTTP OK (/cca/privacy.html, /cca/terms.html, /cca/account-deletion.html, POST /rtdn/)"));
	}

	void StartRtdnListener()
	{
		std::string listenUrl = ReadEnv("GOOGLE_PLAY_RTDN_LISTEN_URL");
		if (listenUrl.empty())
			listenUrl = ReadEnv("CCA_WEB_LISTEN_URL");
		if (listenUrl.empty())
		{
			SYSLOG().Write("[HUB/rtdn] GOOGLE_PLAY_RTDN_LISTEN_URL / CCA_WEB_LISTEN_URL not set; HTTP listener disabled\n");
			return;
		}

		std::lock_guard<std::mutex> lock(g_rtdnMutex);
		if (g_rtdnListener != nullptr)
			return;

		try
		{
			auto listener = std::make_unique<web::http::experimental::listener::http_listener>(
				utility::conversions::to_string_t(listenUrl));
			listener->support(web::http::methods::POST, HandleRtdnPost);
			listener->support(web::http::methods::GET, HandleHttpGet);
			listener->open().wait();
			g_rtdnListener = std::move(listener);
			SYSLOG().Write("[HUB/rtdn] HTTP listener (RTDN + Legal HTML) started on %s\n", listenUrl.c_str());
		}
		catch (const std::exception& ex)
		{
			SYSLOG().Write("[HUB/rtdn] Failed to start HTTP listener on %s: %s\n", listenUrl.c_str(), ex.what());
		}
	}

	void StopRtdnListener()
	{
		std::lock_guard<std::mutex> lock(g_rtdnMutex);
		if (g_rtdnListener == nullptr)
			return;
		try
		{
			g_rtdnListener->close().wait();
		}
		catch (...)
		{
		}
		g_rtdnListener.reset();
	}

	bool AcquireFcmAccessToken(std::string& outProjectId, std::string& outAccessToken, std::string& outErr)
	{
		std::string clientEmail;
		std::string privateKeyPem;
		std::string tokenUri;
		std::string projectId = ReadEnv("FCM_PROJECT_ID");
		{
			std::lock_guard<std::mutex> lock(g_fcmAuthMutex);
			if (!LoadFcmServiceAccountLocked())
			{
				if (!g_warnedFcmNotConfigured)
				{
					g_warnedFcmNotConfigured = true;
					SYSLOG().Write("[HUB/fcm] FCM_SERVICE_ACCOUNT_JSON is not configured\n");
				}
				outErr = "fcm_service_account_not_configured";
				return false;
			}

			if (projectId.empty())
				projectId = g_fcmSaConfig.projectId;
			if (projectId.empty())
			{
				outErr = "fcm_project_id_missing";
				return false;
			}

			const int64_t nowSec = NowEpochSec();
			if (!g_fcmCachedToken.token.empty() && nowSec + 120 < g_fcmCachedToken.expirySec)
			{
				outProjectId = projectId;
				outAccessToken = g_fcmCachedToken.token;
				return true;
			}

			clientEmail = g_fcmSaConfig.clientEmail;
			privateKeyPem = g_fcmSaConfig.privateKeyPem;
			tokenUri = g_fcmSaConfig.tokenUri;
		}

		int64_t expirySec = 0;
		std::string accessToken = ExchangeJwtForAccessToken(
			clientEmail, privateKeyPem, tokenUri,
			kFirebaseMessagingScope, "[HUB/fcm]", expirySec, outErr);
		if (accessToken.empty())
			return false;

		{
			std::lock_guard<std::mutex> lock(g_fcmAuthMutex);
			g_fcmCachedToken.token = accessToken;
			g_fcmCachedToken.expirySec = expirySec;
		}
		outProjectId = projectId;
		outAccessToken = accessToken;
		return true;
	}
}
